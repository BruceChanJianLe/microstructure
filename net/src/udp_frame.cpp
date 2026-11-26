#include "hft/net/udp_frame.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace hft::net {

namespace {

constexpr std::size_t kEthHeader = 14;
constexpr std::size_t kVlanTag = 4;
constexpr std::size_t kIpv4MinHeader = 20;
constexpr std::size_t kUdpHeader = 8;
constexpr std::uint16_t kEtherTypeIpv4 = 0x0800;
constexpr std::uint16_t kEtherTypeVlan = 0x8100;
constexpr std::uint8_t kProtoUdp = 17;

// Network byte order helpers. Bytes are read one at a time, so alignment
// and host endianness never matter.
std::uint16_t load_be16(const std::byte *p) noexcept {
  return static_cast<std::uint16_t>((std::to_integer<unsigned>(p[0]) << 8) |
                                    std::to_integer<unsigned>(p[1]));
}

std::uint32_t load_be32(const std::byte *p) noexcept {
  return (std::to_integer<std::uint32_t>(p[0]) << 24) |
         (std::to_integer<std::uint32_t>(p[1]) << 16) |
         (std::to_integer<std::uint32_t>(p[2]) << 8) |
         std::to_integer<std::uint32_t>(p[3]);
}

void store_be16(std::byte *p, std::uint16_t v) noexcept {
  p[0] = static_cast<std::byte>(v >> 8);
  p[1] = static_cast<std::byte>(v & 0xff);
}

void store_be32(std::byte *p, std::uint32_t v) noexcept {
  p[0] = static_cast<std::byte>(v >> 24);
  p[1] = static_cast<std::byte>((v >> 16) & 0xff);
  p[2] = static_cast<std::byte>((v >> 8) & 0xff);
  p[3] = static_cast<std::byte>(v & 0xff);
}

// RFC 1071 ones'-complement checksum over the IPv4 header.
std::uint16_t ipv4_checksum(const std::byte *header,
                            std::size_t length) noexcept {
  std::uint32_t sum = 0;
  for (std::size_t i = 0; i + 1 < length; i += 2)
    sum += load_be16(header + i);
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  return static_cast<std::uint16_t>(~sum & 0xffff);
}

ParsedFrame fail(FrameError error) noexcept { return {error, {}}; }

} // namespace

const char *to_string(FrameError error) noexcept {
  switch (error) {
  case FrameError::ok:
    return "ok";
  case FrameError::too_short:
    return "frame too short";
  case FrameError::not_ipv4:
    return "not IPv4";
  case FrameError::bad_ip_header:
    return "bad IPv4 header";
  case FrameError::fragmented:
    return "IPv4 fragment";
  case FrameError::not_udp:
    return "not UDP";
  case FrameError::bad_udp_length:
    return "bad UDP length";
  }
  return "unknown";
}

ParsedFrame parse_udp_frame(std::span<const std::byte> frame) noexcept {
  const std::byte *p = frame.data();
  std::size_t size = frame.size();
  if (size < kEthHeader)
    return fail(FrameError::too_short);

  UdpFrame out;
  std::size_t offset = 12; // EtherType follows the two MAC addresses
  std::uint16_t ether_type = load_be16(p + offset);
  if (ether_type == kEtherTypeVlan) {
    if (size < kEthHeader + kVlanTag)
      return fail(FrameError::too_short);
    out.vlan = static_cast<std::uint16_t>(load_be16(p + offset + 2) & 0x0fff);
    offset += kVlanTag;
    ether_type = load_be16(p + offset);
  }
  if (ether_type != kEtherTypeIpv4)
    return fail(FrameError::not_ipv4);
  offset += 2;

  // IPv4 header
  if (size < offset + kIpv4MinHeader)
    return fail(FrameError::too_short);
  const std::byte *ip = p + offset;
  const unsigned version = std::to_integer<unsigned>(ip[0]) >> 4;
  const std::size_t ihl = (std::to_integer<std::size_t>(ip[0]) & 0x0f) * 4;
  const std::size_t total_length = load_be16(ip + 2);
  if (version != 4 || ihl < kIpv4MinHeader || total_length < ihl ||
      offset + total_length > size) {
    return fail(FrameError::bad_ip_header);
  }
  // Frames can be padded to the Ethernet minimum; the IP total length is the
  // truth.
  size = offset + total_length;
  const std::uint16_t flags_fragment = load_be16(ip + 6);
  const bool more_fragments = (flags_fragment & 0x2000) != 0;
  const bool fragment_offset = (flags_fragment & 0x1fff) != 0;
  if (more_fragments || fragment_offset)
    return fail(FrameError::fragmented);
  if (std::to_integer<std::uint8_t>(ip[9]) != kProtoUdp)
    return fail(FrameError::not_udp);
  out.src_addr = load_be32(ip + 12);
  out.dst_addr = load_be32(ip + 16);
  offset += ihl;

  // UDP header
  if (size < offset + kUdpHeader)
    return fail(FrameError::too_short);
  const std::byte *udp = p + offset;
  out.src_port = load_be16(udp);
  out.dst_port = load_be16(udp + 2);
  const std::size_t udp_length = load_be16(udp + 4);
  if (udp_length < kUdpHeader || offset + udp_length > size) {
    return fail(FrameError::bad_udp_length);
  }
  out.payload = frame.subspan(offset + kUdpHeader, udp_length - kUdpHeader);
  return {FrameError::ok, out};
}

void multicast_mac(std::uint32_t group, std::uint8_t (&mac)[6]) noexcept {
  mac[0] = 0x01;
  mac[1] = 0x00;
  mac[2] = 0x5e;
  mac[3] = static_cast<std::uint8_t>((group >> 16) & 0x7f);
  mac[4] = static_cast<std::uint8_t>((group >> 8) & 0xff);
  mac[5] = static_cast<std::uint8_t>(group & 0xff);
}

std::size_t build_udp_frame(std::span<std::byte> out, const FrameSpec &spec,
                            std::span<const std::byte> payload) noexcept {
  const std::size_t ip_length = kIpv4MinHeader + kUdpHeader + payload.size();
  const std::size_t frame_size = kEthHeader + ip_length;
  if (ip_length > 0xffff || out.size() < frame_size)
    return 0;

  std::byte *p = out.data();
  std::memcpy(p, spec.dst_mac, 6);
  std::memcpy(p + 6, spec.src_mac, 6);
  store_be16(p + 12, kEtherTypeIpv4);

  std::byte *ip = p + kEthHeader;
  ip[0] = std::byte{0x45}; // version 4, IHL 5 (20 bytes, no options)
  ip[1] = std::byte{0};    // DSCP/ECN
  store_be16(ip + 2, static_cast<std::uint16_t>(ip_length));
  store_be16(ip + 4, 0);      // identification
  store_be16(ip + 6, 0x4000); // don't fragment
  ip[8] = static_cast<std::byte>(spec.ttl);
  ip[9] = static_cast<std::byte>(kProtoUdp);
  store_be16(ip + 10, 0); // checksum placeholder
  store_be32(ip + 12, spec.src_addr);
  store_be32(ip + 16, spec.dst_addr);
  store_be16(ip + 10, ipv4_checksum(ip, kIpv4MinHeader));

  std::byte *udp = ip + kIpv4MinHeader;
  store_be16(udp, spec.src_port);
  store_be16(udp + 2, spec.dst_port);
  store_be16(udp + 4, static_cast<std::uint16_t>(kUdpHeader + payload.size()));
  store_be16(udp + 6, 0); // no UDP checksum (allowed for IPv4)
  if (!payload.empty())
    std::memcpy(udp + kUdpHeader, payload.data(), payload.size());
  return frame_size;
}

} // namespace hft::net
