#include "hft/net/kernel_udp.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;

// A random administratively scoped group and port per test, so parallel
// runs (and other programs) never see each other's traffic. TTL 0 keeps
// every test packet on this host.
hft::net::MulticastGroup test_group() {
  static std::mt19937 rng{std::random_device{}()};
  std::uniform_int_distribution<std::uint32_t> host(1, 0xfffe);
  std::uniform_int_distribution<int> port(20000, 60000);
  return {0xEFFF0000u | host(rng), static_cast<std::uint16_t>(port(rng)), 0};
}

std::vector<std::byte> bytes(const std::string &text) {
  std::vector<std::byte> out(text.size());
  std::memcpy(out.data(), text.data(), text.size());
  return out;
}

std::string text(std::span<const std::byte> payload) {
  return {reinterpret_cast<const char *>(payload.data()), payload.size()};
}

// Polls until `count` datagrams arrived or two seconds passed.
std::vector<std::string> receive(hft::net::KernelUdpSource &source,
                                 std::size_t count) {
  std::vector<std::string> got;
  std::array<hft::net::Datagram, 16> batch;
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (got.size() < count && std::chrono::steady_clock::now() < deadline) {
    const std::size_t n = source.poll(batch);
    for (std::size_t i = 0; i < n; ++i)
      got.push_back(text(batch[i].payload));
  }
  return got;
}

TEST(KernelUdp, ReceivesWhatTheSenderSends) {
  const auto group = test_group();
  hft::net::KernelUdpSource source(group);
  hft::net::MulticastSender sender(group);
  ASSERT_TRUE(sender.send(bytes("first")));
  ASSERT_TRUE(sender.send(bytes("second")));
  ASSERT_TRUE(sender.send(bytes("third")));
  EXPECT_EQ(receive(source, 3),
            (std::vector<std::string>{"first", "second", "third"}));
  EXPECT_EQ(source.stats().received, 3u);
}

TEST(KernelUdp, StampsEachDatagramWithTheKernelReceiveTime) {
  const auto group = test_group();
  hft::net::KernelUdpSource source(group);
  hft::net::MulticastSender sender(group);
  const auto before = std::chrono::system_clock::now();
  ASSERT_TRUE(sender.send(bytes("stamp me")));
  std::array<hft::net::Datagram, 4> batch;
  std::size_t n = 0;
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (n == 0 && std::chrono::steady_clock::now() < deadline)
    n = source.poll(batch);
  ASSERT_EQ(n, 1u);
  const auto &d = batch[0];
  EXPECT_EQ(d.stamp_kind, hft::net::StampKind::kernel_realtime);
  const auto stamped = std::chrono::system_clock::time_point(
      std::chrono::duration_cast<std::chrono::system_clock::duration>(
          std::chrono::nanoseconds(d.stamp_ns)));
  EXPECT_GE(stamped, before - 1ms); // macOS stamps in whole microseconds
  EXPECT_LE(stamped, std::chrono::system_clock::now());
  EXPECT_NE(d.rx_ticks, 0u);
  EXPECT_NE(d.src_port, 0);
}

TEST(KernelUdp, ReturnsManyDatagramsInOnePoll) {
  const auto group = test_group();
  hft::net::KernelUdpSource source(group, {.batch = 32});
  hft::net::MulticastSender sender(group);
  for (int i = 0; i < 20; ++i)
    ASSERT_TRUE(sender.send(bytes("m" + std::to_string(i))));
  std::this_thread::sleep_for(50ms); // let all 20 queue up in the socket
  std::array<hft::net::Datagram, 32> batch;
  const std::size_t n = source.poll(batch);
  EXPECT_EQ(n, 20u);
  EXPECT_EQ(text(batch[0].payload), "m0");
  EXPECT_EQ(text(batch[19].payload), "m19");
}

TEST(KernelUdp, CountsDatagramsTooBigForASlot) {
  const auto group = test_group();
  hft::net::KernelUdpSource source(group, {.max_datagram = 8});
  hft::net::MulticastSender sender(group);
  ASSERT_TRUE(sender.send(bytes("this does not fit in eight bytes")));
  ASSERT_TRUE(sender.send(bytes("fits")));
  EXPECT_EQ(receive(source, 1), std::vector<std::string>{"fits"});
  EXPECT_EQ(source.stats().truncated, 1u);
}

TEST(KernelUdp, IgnoresOtherGroupsOnTheSamePort) {
  const auto group = test_group();
  auto other = group;
  other.group ^= 0x1; // a neighbouring group, same port
  hft::net::KernelUdpSource source(group);
  hft::net::KernelUdpSource bystander(
      other); // joins the other group, so its traffic is delivered
  hft::net::MulticastSender to_other(other);
  hft::net::MulticastSender to_us(group);
  ASSERT_TRUE(to_other.send(bytes("not for us")));
  ASSERT_TRUE(to_us.send(bytes("for us")));
  EXPECT_EQ(receive(source, 2), std::vector<std::string>{"for us"});
}

TEST(KernelUdp, PollWithNothingToReadReturnsImmediately) {
  hft::net::KernelUdpSource source(test_group());
  std::array<hft::net::Datagram, 8> batch;
  const auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(source.poll(batch), 0u);
  EXPECT_LT(std::chrono::steady_clock::now() - start, 10ms);
}

} // namespace
