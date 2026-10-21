#pragma once

// Kernel UDP multicast: the portable PacketSource, and a matching sender.

// On Linux it asks for receive stamps with SO_TIMESTAMPING: the kernel's
// software stamp always, and the NIC's hardware stamp, which arrives only
// when the NIC has been told to stamp (timestamping.hpp). The kernel turns
// receive stamping on through deferred work, so the first datagrams of a
// fresh socket can arrive without a stamp: they are counted
// (SourceStats::unstamped), never stamped 0.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "hft/net/packet_source.hpp"

namespace hft::net {

struct KernelUdpOptions {
  // bytes per receive slot; longer datagrams count as truncated
  std::size_t max_datagram = 2048;
  // receive slots: the most datagrams one poll() returns
  std::size_t batch = 64;
  // SO_RCVBUF in bytes; 0 keeps the system default
  int receive_buffer = 0;
  // the kernel's receive stamp on each datagram, and on Linux the NIC's when it
  // makes one
  bool kernel_timestamps = true;
};

class KernelUdpSource final : public PacketSource {
public:
  // Opens a non-blocking UDP socket bound to group.port and joins the group
  // on group.interface (0: the kernel picks the interface from its routes).
  // Throws std::system_error naming the call that failed.
  explicit KernelUdpSource(MulticastGroup group, KernelUdpOptions options = {});
  ~KernelUdpSource() override;
  KernelUdpSource(const KernelUdpSource &) = delete;
  KernelUdpSource &operator=(const KernelUdpSource &) = delete;

  std::size_t poll(std::span<Datagram> out) override;
  [[nodiscard]] std::string_view name() const noexcept override {
    return "kernel-udp";
  }
  [[nodiscard]] SourceStats stats() const noexcept override { return stats_; }

private:
  struct Slots; // per-slot buffers and message headers (platform specific)

  int fd_ = -1;
  KernelUdpOptions options_;
  std::vector<std::byte> slab_; // batch * max_datagram bytes, allocated once
  std::unique_ptr<Slots> slots_;
  SourceStats stats_;
};

struct SenderOptions {
  // 0 keeps packets on this host (delivered locally, never put on a wire).
  // Use 1 or more only when another machine should receive them.
  int ttl = 0;
  // local IPv4 address to send from; 0: kernel's choice
  std::uint32_t interface = 0;
  // also deliver to receivers on this host
  bool loopback = true;
};

// Sends datagrams to one multicast group.
class MulticastSender {
public:
  MulticastSender(MulticastGroup group, SenderOptions options = {});
  ~MulticastSender();
  MulticastSender(const MulticastSender &) = delete;
  MulticastSender &operator=(const MulticastSender &) = delete;

  // Sends one datagram; returns false when the kernel refused it (for
  // example ENOBUFS under load). Throws std::system_error on other errors.
  bool send(std::span<const std::byte> payload);

private:
  int fd_ = -1;
};

} // namespace hft::net
