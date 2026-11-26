#include "hft/net/packet_source.hpp"

#include <gtest/gtest.h>

#include <stdexcept>

namespace {

TEST(Ipv4, ParsesAndFormats) {
  EXPECT_EQ(hft::net::parse_ipv4("239.255.0.1"), 0xEFFF0001u);
  EXPECT_EQ(hft::net::ipv4_to_string(0x0A0A0A9B), "10.10.10.155");
  for (const char *bad : {"", "1.2.3", "1.2.3.4.5", "256.1.1.1", "1..2.3",
                          "a.b.c.d", "1.2.3.4 "}) {
    EXPECT_THROW((void)hft::net::parse_ipv4(bad), std::invalid_argument) << bad;
  }
}

TEST(Group, ParsesGroupPortAndInterface) {
  const auto g = hft::net::parse_group("239.255.0.1:5001");
  EXPECT_EQ(g.group, 0xEFFF0001u);
  EXPECT_EQ(g.port, 5001);
  EXPECT_EQ(g.interface, 0u);
  const auto h = hft::net::parse_group("239.1.2.3:6000@10.10.10.155");
  EXPECT_EQ(h.interface, 0x0A0A0A9Bu);
}

TEST(Group, RejectsNonMulticastAndBadPorts) {
  for (const char *bad :
       {"10.0.0.1:5001", "239.255.0.1", "239.255.0.1:0", "239.255.0.1:70000",
        "239.255.0.1:x", "239.255.0.1:5001@nope"}) {
    EXPECT_THROW((void)hft::net::parse_group(bad), std::invalid_argument)
        << bad;
  }
}

} // namespace
