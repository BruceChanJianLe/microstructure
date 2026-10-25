#include "hft/net/dpdk_source.hpp"

#include <rte_eal.h>
#include <rte_errno.h>
#include <rte_ethdev.h>
#include <rte_mbuf.h>
#include <rte_mempool.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

#include "hft/common/clock.hpp"
#include "hft/net/udp_frame.hpp"

namespace hft::net {

namespace {

bool g_eal_up = false;
std::vector<std::uint16_t>
    g_closed_ports; // closing removes a port until the process restarts

[[noreturn]] void fail(const std::string &what, int err) {
  throw std::runtime_error(what +
                           " failed: " + rte_strerror(err < 0 ? -err : err));
}

// rte_pktmbuf_mtod() is a macro with C-style casts; this is the same thing.
const std::byte *frame_data(const rte_mbuf *m) noexcept {
  return static_cast<const std::byte *>(m->buf_addr) + m->data_off;
}

} // namespace

Eal::Eal(const std::vector<std::string> &args) {
  if (g_eal_up)
    throw std::logic_error("DPDK's EAL is already initialised in this process");
  std::vector<std::string> owned;
  owned.reserve(args.size() + 1);
  owned.emplace_back("hft"); // argv[0]
  owned.insert(owned.end(), args.begin(), args.end());
  std::vector<char *> argv;
  for (auto &a : owned)
    argv.push_back(a.data());
  if (rte_eal_init(static_cast<int>(argv.size()), argv.data()) < 0) {
    fail("rte_eal_init", rte_errno);
  }
  g_eal_up = true;
}

Eal::~Eal() {
  rte_eal_cleanup();
  g_eal_up = false;
}

std::uint16_t Eal::port_count() noexcept { return rte_eth_dev_count_avail(); }

DpdkSource::DpdkSource(DpdkOptions options) : options_(options) {
  if (!g_eal_up)
    throw std::logic_error("create an hft::net::Eal before a DpdkSource");
  const std::uint16_t port = options_.port;
  if (std::find(g_closed_ports.begin(), g_closed_ports.end(), port) !=
      g_closed_ports.end()) {
    throw std::logic_error("DPDK port " + std::to_string(port) +
                           " was closed by an earlier DpdkSource; open each "
                           "port once per process");
  }
  if (!rte_eth_dev_is_valid_port(port)) {
    throw std::runtime_error(
        "no DPDK port " + std::to_string(port) +
        ": bind a NIC to vfio-pci, or pass a --vdev to the EAL");
  }
  const int socket = rte_eth_dev_socket_id(port);
  const std::string pool_name = "hft_rx_" + std::to_string(port);
  pool_ = rte_pktmbuf_pool_create(pool_name.c_str(), options_.mbufs, 256, 0,
                                  RTE_MBUF_DEFAULT_BUF_SIZE, socket);
  if (pool_ == nullptr)
    fail("rte_pktmbuf_pool_create", rte_errno);

  rte_eth_conf conf{}; // one queue pair, no RSS, no offloads
  int rc = rte_eth_dev_configure(port, 1, 1, &conf);
  if (rc != 0)
    fail("rte_eth_dev_configure", rc);
  std::uint16_t rxd = options_.rx_descriptors;
  std::uint16_t txd = options_.tx_descriptors;
  rc = rte_eth_dev_adjust_nb_rx_tx_desc(port, &rxd, &txd);
  if (rc != 0)
    fail("rte_eth_dev_adjust_nb_rx_tx_desc", rc);
  rc = rte_eth_rx_queue_setup(port, 0, rxd, static_cast<unsigned>(socket),
                              nullptr, pool_);
  if (rc != 0)
    fail("rte_eth_rx_queue_setup", rc);
  rc = rte_eth_tx_queue_setup(port, 0, txd, static_cast<unsigned>(socket),
                              nullptr);
  if (rc != 0)
    fail("rte_eth_tx_queue_setup", rc);
  rc = rte_eth_dev_start(port);
  if (rc != 0)
    fail("rte_eth_dev_start", rc);
  // A NIC drops multicast frames it has not been told about. Accept them all
  // and filter in software; not every driver supports this (ring ports don't).
  rc = rte_eth_allmulticast_enable(port);
  if (rc != 0 && rc != -ENOTSUP)
    fail("rte_eth_allmulticast_enable", rc);

  burst_.resize(options_.burst);
  held_.reserve(options_.burst);
}

DpdkSource::~DpdkSource() {
  release_held();
  rte_eth_dev_stop(options_.port);
  rte_eth_dev_close(options_.port); // for a --vdev this removes the port
  g_closed_ports.push_back(options_.port);
  rte_mempool_free(pool_);
}

void DpdkSource::release_held() noexcept {
  if (!held_.empty()) {
    rte_pktmbuf_free_bulk(held_.data(), static_cast<unsigned>(held_.size()));
    held_.clear();
  }
}

std::size_t DpdkSource::poll(std::span<Datagram> out) {
  release_held(); // the caller is done with the previous payloads
  const auto want = static_cast<std::uint16_t>(
      std::min<std::size_t>(out.size(), burst_.size()));
  if (want == 0)
    return 0;
  const std::uint16_t n =
      rte_eth_rx_burst(options_.port, 0, burst_.data(), want);
  if (n == 0)
    return 0;
  const std::uint64_t ticks = hft::cycles();

  std::size_t written = 0;
  for (std::uint16_t i = 0; i < n; ++i) {
    rte_mbuf *m = burst_[i];
    if (m->nb_segs != 1) { // a datagram this small never spans buffers
      ++stats_.malformed;
      rte_pktmbuf_free(m);
      continue;
    }
    const ParsedFrame parsed = parse_udp_frame({frame_data(m), m->data_len});
    if (!parsed.ok()) {
      // ARP, IGMP, IPv6 and TCP are normal traffic on a real network, not
      // errors.
      const bool foreign = parsed.error == FrameError::not_ipv4 ||
                           parsed.error == FrameError::not_udp;
      ++(foreign ? stats_.filtered : stats_.malformed);
      rte_pktmbuf_free(m);
      continue;
    }
    const UdpFrame &f = parsed.frame;
    if (f.dst_addr != options_.group.group ||
        f.dst_port != options_.group.port) {
      ++stats_.filtered;
      rte_pktmbuf_free(m);
      continue;
    }
    Datagram &d = out[written++];
    d.payload = f.payload; // points into the mbuf: zero-copy
    d.src_addr = f.src_addr;
    d.src_port = f.src_port;
    d.rx_ticks = ticks;
    d.stamp_ns = 0;
    d.stamp_kind = StampKind::none;
    held_.push_back(m);
  }
  stats_.received += written;
  return written;
}

std::size_t
DpdkSource::transmit(std::span<const std::span<const std::byte>> frames) {
  std::vector<rte_mbuf *> mbufs;
  mbufs.reserve(frames.size());
  for (const auto &frame : frames) {
    rte_mbuf *m = rte_pktmbuf_alloc(pool_);
    if (m == nullptr)
      break;
    char *dst = rte_pktmbuf_append(m, static_cast<std::uint16_t>(frame.size()));
    if (dst == nullptr) {
      rte_pktmbuf_free(m);
      break;
    }
    std::memcpy(dst, frame.data(), frame.size());
    mbufs.push_back(m);
  }
  const std::uint16_t sent = rte_eth_tx_burst(
      options_.port, 0, mbufs.data(), static_cast<std::uint16_t>(mbufs.size()));
  for (std::size_t i = sent; i < mbufs.size(); ++i)
    rte_pktmbuf_free(mbufs[i]);
  return sent;
}

} // namespace hft::net
