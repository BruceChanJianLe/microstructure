// DpdkSource against a DPDK ring port: no NIC, no root, real rx_burst path.
// net_ring's transmit and receive share one ring, so frames sent with
// transmit() come back through poll(). Like a real feed handler, the process
// opens the port once: every test uses the same source.
#include "hft/net/dpdk_source.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "hft/net/udp_frame.hpp"

namespace {

constexpr std::uint32_t kGroup = 0xEFFF0001; // 239.255.0.1
constexpr std::uint16_t kPort = 5001;

std::vector<std::byte> udp_frame(const std::string &payload,
                                 std::uint32_t dst = kGroup,
                                 std::uint16_t port = kPort) {
  hft::net::FrameSpec spec;
  hft::net::multicast_mac(dst, spec.dst_mac);
  spec.src_mac[0] = 0x02;
  spec.src_addr = 0x0A0A0A01;
  spec.dst_addr = dst;
  spec.src_port = 40000;
  spec.dst_port = port;
  std::vector<std::byte> frame(hft::net::udp_frame_size(payload.size()));
  std::vector<std::byte> data(payload.size());
  std::memcpy(data.data(), payload.data(), payload.size());
  EXPECT_EQ(hft::net::build_udp_frame(frame, spec, data), frame.size());
  return frame;
}

std::string text(std::span<const std::byte> p) {
  return {reinterpret_cast<const char *>(p.data()), p.size()};
}

hft::net::DpdkSource *g_source = nullptr; // created in main(), after the EAL

// The shared source, with nothing left in the ring from an earlier test.
hft::net::DpdkSource &fresh_source() {
  std::array<hft::net::Datagram, 32> batch;
  while (g_source->poll(batch) != 0) {
  }
  return *g_source;
}

std::size_t send(hft::net::DpdkSource &src,
                 const std::vector<std::vector<std::byte>> &frames) {
  std::vector<std::span<const std::byte>> views(frames.begin(), frames.end());
  return src.transmit(views);
}

TEST(DpdkSource, SeesTheRingPort) { EXPECT_GE(hft::net::Eal::port_count(), 1); }

TEST(DpdkSource, ReceivesDatagramsForItsGroup) {
  auto &source = fresh_source();
  const auto before = source.stats();
  ASSERT_EQ(send(source, {udp_frame("bid 99.98"), udp_frame("ask 100.02")}),
            2u);
  std::array<hft::net::Datagram, 8> batch;
  const std::size_t n = source.poll(batch);
  ASSERT_EQ(n, 2u);
  EXPECT_EQ(text(batch[0].payload), "bid 99.98");
  EXPECT_EQ(text(batch[1].payload), "ask 100.02");
  EXPECT_EQ(batch[0].src_addr, 0x0A0A0A01u);
  EXPECT_EQ(batch[0].src_port, 40000);
  EXPECT_NE(batch[0].rx_ticks, 0u);
  EXPECT_EQ(source.stats().received - before.received, 2u);
}

TEST(DpdkSource, FiltersEverythingElseInSoftware) {
  auto &source = fresh_source();
  const auto before = source.stats();
  auto arp = udp_frame("arp");
  arp.at(12) = std::byte{0x08};
  arp.at(13) = std::byte{0x06};
  auto runt = udp_frame("cut short");
  runt.resize(20);
  ASSERT_EQ(send(source, {udp_frame("other group", kGroup + 1),
                          udp_frame("other port", kGroup, 6000), arp, runt,
                          udp_frame("ours")}),
            5u);
  std::array<hft::net::Datagram, 8> batch;
  const std::size_t n = source.poll(batch);
  ASSERT_EQ(n, 1u);
  EXPECT_EQ(text(batch[0].payload), "ours");
  const auto s = source.stats();
  EXPECT_EQ(s.filtered - before.filtered, 3u);   // other group, other port, ARP
  EXPECT_EQ(s.malformed - before.malformed, 1u); // the runt
}

TEST(DpdkSource, NeverReturnsMoreThanTheCallerAskedFor) {
  auto &source = fresh_source();
  std::vector<std::vector<std::byte>> frames;
  for (int i = 0; i < 10; ++i)
    frames.push_back(udp_frame("m" + std::to_string(i)));
  ASSERT_EQ(send(source, frames), 10u);
  std::array<hft::net::Datagram, 4> batch;
  EXPECT_EQ(source.poll(batch), 4u);
  EXPECT_EQ(text(batch[0].payload), "m0");
  EXPECT_EQ(source.poll(batch), 4u);
  EXPECT_EQ(text(batch[0].payload), "m4");
  EXPECT_EQ(source.poll(batch), 2u);
}

// Every received mbuf must go back to the pool on the next poll(); a leak
// would exhaust the 8191-buffer pool long before 50,000 datagrams.
TEST(DpdkSource, ReturnsEveryBufferToThePool) {
  auto &source = fresh_source();
  const auto frame = udp_frame("tick");
  const std::vector<std::span<const std::byte>> one{frame};
  std::array<hft::net::Datagram, 32> batch;
  std::size_t received = 0;
  for (int i = 0; i < 50'000; ++i) {
    ASSERT_EQ(source.transmit(one), 1u)
        << "pool exhausted after " << i << " datagrams";
    received += source.poll(batch);
  }
  EXPECT_EQ(received, 50'000u);
}

TEST(DpdkSource, RejectsAPortThatDoesNotExist) {
  EXPECT_EQ(hft::net::Eal::port_count(), 1); // only the ring port
  hft::net::DpdkOptions options;
  options.port = 1;
  EXPECT_THROW(hft::net::DpdkSource{options}, std::runtime_error);
}

} // namespace

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  if (::testing::GTEST_FLAG(list_tests))
    return RUN_ALL_TESTS(); // test discovery: no EAL
  // Unprivileged EAL: in-memory hugepages, no PCI devices, one ring port.
  std::optional<hft::net::Eal> eal;
  try {
    eal.emplace(std::vector<std::string>{
        "-l", "0", "--in-memory", "--no-pci", "--no-telemetry",
        "--iova-mode=va", "--log-level=warning", "--vdev=net_ring0"});
  } catch (const std::exception &e) {
    std::fprintf(stderr, "cannot start DPDK's EAL: %s\n", e.what());
    return 1;
  }
  hft::net::DpdkOptions options;
  options.port = 0;
  options.group = {kGroup, kPort, 0};
  hft::net::DpdkSource source(options);
  g_source = &source;
  return RUN_ALL_TESTS();
}
