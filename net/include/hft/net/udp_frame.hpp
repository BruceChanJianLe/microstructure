#pragma once

// Ethernet / IPv4 / UDP frames: parse what a NIC hands us, build what we send.
//
// A kernel socket does this work for you. Bypass the kernel (DPDK, AF_XDP)
// and every received frame is raw Ethernet: you must check each header
// yourself before trusting the payload. parse_udp_frame() is that check.

#include <cstddef>
#include <cstdint>
#include <span>

namespace hft::net {

enum class FrameError : std::uint8_t {
  ok,
  too_short,     // shorter than the headers it claims to have
  not_ipv4,      // EtherType is not IPv4 (ARP, IPv6, LLDP, ...)
  bad_ip_header, // IPv4 version/IHL/total length inconsistent with the frame
  fragmented,    // IPv4 fragment: market data never relies on fragmentation
  not_udp,       // another IP protocol (TCP, ICMP, IGMP, ...)
  bad_udp_length,
};

[[nodiscard]] const char* to_string(FrameError error) noexcept;

struct UdpFrame {
  std::uint32_t src_addr = 0;  // host byte order
  std::uint32_t dst_addr = 0;
  std::uint16_t src_port = 0;
  std::uint16_t dst_port = 0;
  std::uint16_t vlan = 0;      // 802.1Q VLAN id, 0 when untagged
  std::span<const std::byte> payload;
};

struct ParsedFrame {
  FrameError error = FrameError::ok;
  UdpFrame frame;  // meaningful only when error == ok

  [[nodiscard]] bool ok() const noexcept { return error == FrameError::ok; }
};

// Validates Ethernet II (optionally one 802.1Q tag), IPv4 and UDP headers and
// returns a view of the UDP payload. Never reads outside `frame`. Checksums
// are not verified: the NIC already checked the Ethernet CRC, and IPv4/UDP
// checksum offload is configured per NIC.
[[nodiscard]] ParsedFrame parse_udp_frame(std::span<const std::byte> frame) noexcept;

struct FrameSpec {
  std::uint8_t dst_mac[6] = {};
  std::uint8_t src_mac[6] = {};
  std::uint32_t src_addr = 0;
  std::uint32_t dst_addr = 0;
  std::uint16_t src_port = 0;
  std::uint16_t dst_port = 0;
  std::uint8_t ttl = 1;
};

// Ethernet multicast MAC for an IPv4 group: 01:00:5e + low 23 bits of the group.
void multicast_mac(std::uint32_t group, std::uint8_t (&mac)[6]) noexcept;

// Size of the frame build_udp_frame() writes for a payload of `payload_size`.
[[nodiscard]] constexpr std::size_t udp_frame_size(std::size_t payload_size) noexcept {
  return 14 + 20 + 8 + payload_size;
}

// Writes an untagged Ethernet + IPv4 (with header checksum) + UDP frame
// carrying `payload` into `out` and returns its size, or 0 when `out` is too
// small or the payload does not fit in one IPv4 packet.
[[nodiscard]] std::size_t build_udp_frame(std::span<std::byte> out, const FrameSpec& spec,
                                          std::span<const std::byte> payload) noexcept;

}  // namespace hft::net
