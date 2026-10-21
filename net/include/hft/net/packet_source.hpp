#pragma once

// PacketSource: one interface for every way a UDP datagram can reach us.
//
// The rest of the stack (the feed handler) reads market data through this
// interface and does not carte which backend delivered it:
//
//  KernelUdpSource  ordinary sockets: portable, works anywhere
//  DpdkSource       DPDK poll-mode driver: the kernel is bypassed
//  AfXdpSource      AF_XDP: an XDP program steers only our feed past the kernel
//
// poll() never blocks. If fills a caller-provided array and returns how many
// datagrams it wrote. The payload views point into the backend's own buffers
// (socket slab, DPDK mbufs or the AF_XDP UMEM) and stay valid until the next
// poll() call on the same source, so the hot path copies nothing.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace hft::net {

// Where a timestamp came from, and so which clokc it is on.
// Only stamps on one clock can be subtracted: see hop() in timestamping.hpp
enum class StampKind : std::uint8_t {
  none,
  // kernel's software receive stamp: CLOCK_REALTIME, ns
  kernel_realtime,
  // NIC's hardware receive stamp: its PTP hardware clock, ns
  nic_phc,
  // Application's CLOCK_REALTIME (realtime_ns())
  realtime,
  // CLOCK_MONOTONIC (steady_ns())
  steady,
};

struct Datagram {
  // valid until the next poll()
  std::span<const std::byte> payload;
  // IPv4 source address, host byte order
  std::uint32_t src_addr = 0;
  std::uint16_t src_port = 0;
  // hft::cycles() when poll() received it
  std::uint64_t rx_ticks = 0;
  // backend timestamp, see stamp_kind
  std::int64_t stamp_ns = 0;
  StampKind stamp_kind = StampKind::none;
  // the NIC's hardware receive stamp (StampKind::nic_phc); 0 if none
  std::int64_t nic_stamped_ns = 0;
};

struct SourceStats {
  std::uint64_t received = 0;  // datagrams handed to the caller
  std::uint64_t filtered = 0;  // frames that were not for our group/port
  std::uint64_t malformed = 0; // frames that failed to parse
  std::uint64_t truncated = 0; // datagrams larger than the receive buffer
  std::uint64_t unstamped = 0; // asked for the kernel's receive stamp, got none
  std::uint64_t nic_stamped = 0; // carried the NIC's hardware stamp
};

class PacketSource {
public:
  virtual ~PacketSource() = default;

  // Receives up to out.size() datagrams without blocking and returns how many
  // were written to out. Invalidates the payloads of the previous call.
  virtual std::size_t poll(std::span<Datagram> out) = 0;

  [[nodiscard]] virtual std::string_view name() const noexcept = 0;
  [[nodiscard]] virtual SourceStats stats() const noexcept = 0;
};

// A multicast group, its UDP port, and the local interface to join it on.
struct MulticastGroup {
  std::uint32_t group = 0; // e.g. 239.255.0.1, host byte order
  std::uint16_t port = 0;
  std::uint32_t interface = 0; // local IPv4 address; 0 lets the kernel choose
};

// Parses "239.255.0.1:5001" or "239.255.0.1:5001@10.10.10.155" (join on the
// interface that owns that address). Throws std::invalid_argument when the
// text is malformed or the address is not an IPv4 multicast address.
[[nodiscard]] MulticastGroup parse_group(std::string_view text);

// Dotted-quad text for a host-byte-order IPv4 address.
[[nodiscard]] std::string ipv4_to_string(std::uint32_t addr);

// Parses a dotted-quad IPv4 address; throws std::invalid_argument.
[[nodiscard]] std::uint32_t parse_ipv4(std::string_view text);
} // namespace hft::net
