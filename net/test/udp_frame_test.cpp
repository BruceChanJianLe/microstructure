#include "hft/net/udp_frame.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <vector>

namespace {

using hft::net::FrameError;

std::vector<std::byte> bytes(const char *text) {
  std::vector<std::byte> out(std::strlen(text));
  std::memcpy(out.data(), text, out.size());
  return out;
}

hft::net::FrameSpec spec() {
  hft::net::FrameSpec s;
  hft::net::multicast_mac(0xEFFF0001, s.dst_mac); // 239.255.0.1
  s.src_mac[0] = 0x02;
  s.src_addr = 0x0A0A0A9B; // 10.10.10.155
  s.dst_addr = 0xEFFF0001;
  s.src_port = 40000;
  s.dst_port = 5001;
  return s;
}

std::vector<std::byte> frame_with(const char *payload) {
  const auto data = bytes(payload);
  std::vector<std::byte> frame(hft::net::udp_frame_size(data.size()));
  EXPECT_EQ(hft::net::build_udp_frame(frame, spec(), data), frame.size());
  return frame;
}

TEST(UdpFrame, BuildThenParseRoundTrips) {
  const auto frame = frame_with("hello, market");
  const auto parsed = hft::net::parse_udp_frame(frame);
  ASSERT_TRUE(parsed.ok()) << hft::net::to_string(parsed.error);
  EXPECT_EQ(parsed.frame.src_addr, 0x0A0A0A9Bu);
  EXPECT_EQ(parsed.frame.dst_addr, 0xEFFF0001u);
  EXPECT_EQ(parsed.frame.src_port, 40000);
  EXPECT_EQ(parsed.frame.dst_port, 5001);
  EXPECT_EQ(parsed.frame.vlan, 0);
  ASSERT_EQ(parsed.frame.payload.size(), 13u);
  EXPECT_EQ(std::memcmp(parsed.frame.payload.data(), "hello, market", 13), 0);
}

TEST(UdpFrame, WritesAValidIpv4HeaderChecksum) {
  const auto frame = frame_with("x");
  // Summing the header including its checksum must give 0xffff.
  std::uint32_t sum = 0;
  for (std::size_t i = 14; i < 34; i += 2) {
    sum += (std::to_integer<std::uint32_t>(frame[i]) << 8) |
           std::to_integer<std::uint32_t>(frame[i + 1]);
  }
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  EXPECT_EQ(sum, 0xffffu);
}

TEST(UdpFrame, IgnoresEthernetPadding) {
  auto frame = frame_with("ab"); // 44 bytes, below the 60-byte Ethernet minimum
  frame.resize(60, std::byte{0xEE});
  const auto parsed = hft::net::parse_udp_frame(frame);
  ASSERT_TRUE(parsed.ok());
  EXPECT_EQ(parsed.frame.payload.size(), 2u);
}

TEST(UdpFrame, ReadsAVlanTag) {
  const auto plain = frame_with("v");
  std::vector<std::byte> tagged(plain.begin(), plain.begin() + 12);
  for (auto b : {0x81, 0x00, 0x00, 0x2A})
    tagged.push_back(static_cast<std::byte>(b)); // VLAN 42
  tagged.insert(tagged.end(), plain.begin() + 12, plain.end());
  const auto parsed = hft::net::parse_udp_frame(tagged);
  ASSERT_TRUE(parsed.ok());
  EXPECT_EQ(parsed.frame.vlan, 42);
  EXPECT_EQ(parsed.frame.dst_port, 5001);
}

TEST(UdpFrame, RejectsWhatIsNotAUdpDatagram) {
  const auto good = frame_with("payload");

  auto arp = good;
  arp.at(12) = std::byte{0x08};
  arp.at(13) = std::byte{0x06};
  EXPECT_EQ(hft::net::parse_udp_frame(arp).error, FrameError::not_ipv4);

  auto tcp = good;
  tcp.at(14 + 9) = std::byte{6};
  EXPECT_EQ(hft::net::parse_udp_frame(tcp).error, FrameError::not_udp);

  auto fragment = good;
  fragment.at(14 + 6) = std::byte{0x20}; // more-fragments flag
  EXPECT_EQ(hft::net::parse_udp_frame(fragment).error, FrameError::fragmented);

  auto ipv6ish = good;
  ipv6ish.at(14) = std::byte{0x65}; // version 6 in an IPv4 EtherType
  EXPECT_EQ(hft::net::parse_udp_frame(ipv6ish).error,
            FrameError::bad_ip_header);

  auto long_udp = good;
  long_udp.at(14 + 20 + 5) = std::byte{0xff}; // UDP length beyond the IP packet
  EXPECT_EQ(hft::net::parse_udp_frame(long_udp).error,
            FrameError::bad_udp_length);
}

TEST(UdpFrame, NeverReadsPastTheEnd) {
  const auto good = frame_with("payload");
  for (std::size_t n = 0; n < good.size() - 7; ++n) {
    const auto parsed = hft::net::parse_udp_frame(std::span(good.data(), n));
    EXPECT_FALSE(parsed.ok()) << "length " << n;
  }
}

TEST(UdpFrame, BuildRefusesAShortBuffer) {
  const auto data = bytes("too big for the buffer");
  std::array<std::byte, 40> small{};
  EXPECT_EQ(hft::net::build_udp_frame(small, spec(), data), 0u);
}

TEST(UdpFrame, MapsMulticastGroupsToMacs) {
  std::uint8_t mac[6];
  hft::net::multicast_mac(0xEFFF0001, mac); // 239.255.0.1
  EXPECT_EQ(mac[0], 0x01);
  EXPECT_EQ(mac[1], 0x00);
  EXPECT_EQ(mac[2], 0x5e);
  EXPECT_EQ(mac[3], 0x7f); // only the low 23 bits survive
  EXPECT_EQ(mac[4], 0x00);
  EXPECT_EQ(mac[5], 0x01);
}

} // namespace
