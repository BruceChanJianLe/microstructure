#pragma once

// DpdkSource: the kernel-bypass PacketSource.

// DPDK's poll-mode driver hands us raw Ethernet frames straight from the
// NIC's receive ring into hugepage-backed buffers (mbufs). No interrupt, no
// system call, no copy. poll() is one rte_eth_rx_burst() call: everything a
// kernel socket would do for us (checking headers, filtering by group and
// port) happens here, in user space, with parse_udp_frame().

// Built only when CMake finds libdpdk (pkg-config); see net/CMakeLists.txt.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "hft/net/packet_source.hpp"

struct rte_mbuf;
struct rte_mempool;

namespace hft::net {

// DPDK's Environment Abstraction Layer. Exactly one per process, created
// before any DpdkSource and destroyed after the last one. The arguments are
// DPDK's command line, e.g. {"-l", "2", "--in-memory", "--vdev=net_ring0"}.
class Eal {
public:
  explicit Eal(const std::vector<std::string> &args);
  ~Eal();
  Eal(const Eal &) = delete;
  Eal &operator=(const Eal &) = delete;

  // Ports DPDK found: physical NICs bound to vfio-pci, plus any --vdev.
  [[nodiscard]] static std::uint16_t port_count() noexcept;
};

struct DpdkOptions {
  // DPDK port id
  std::uint16_t port = 0;
  // datagrams for anything else count as filtered
  MulticastGroup group;
  // receive ring size
  std::uint16_t rx_descriptors = 1024;
  // transmit ring size (used by transmit())
  std::uint16_t tx_descriptors = 512;
  // packet buffers in the pool (2^n - 1 is optimal)
  std::uint32_t mbufs = 8191;
  // most frames one rx_burst may return
  std::uint16_t burst = 32;
};

class DpdkSource final : public PacketSource {
public:
  // Configures and starts the port with one receive and one transmit queue.
  // Requires an Eal. Throws std::runtime_error naming the DPDK call that
  // failed. A port is opened once per process: the destructor closes it, and
  // DPDK does not bring a closed port back until the process restarts.
  explicit DpdkSource(DpdkOptions options);
  ~DpdkSource() override;
  DpdkSource(const DpdkSource &) = delete;
  DpdkSource &operator=(const DpdkSource &) = delete;

  std::size_t poll(std::span<Datagram> out) override;
  [[nodiscard]] std::string_view name() const noexcept override {
    return "dpdk";
  }
  [[nodiscard]] SourceStats stats() const noexcept override { return stats_; }

  // Sends raw Ethernet frames out of the same port; returns how many the
  // driver accepted. Tests use it to inject traffic through a ring port.
  std::size_t transmit(std::span<const std::span<const std::byte>> frames);

private:
  void release_held() noexcept;

  DpdkOptions options_;
  rte_mempool *pool_ = nullptr;
  std::vector<rte_mbuf *> burst_; // filled by rx_burst
  std::vector<rte_mbuf *>
      held_; // mbufs behind the payloads returned by the last poll()
  SourceStats stats_;
};

} // namespace hft::net
