#include "hft/net/udp_socket.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <thread>

namespace {

using hft::net::UdpSocket;

TEST(UdpSocket, SendsToAnotherSocketAndRepliesToTheSender) {
  UdpSocket server, client;
  ASSERT_NE(server.local().port, 0);
  const std::array<std::byte, 3> ask{std::byte{1}, std::byte{2}, std::byte{3}};
  ASSERT_TRUE(client.send_to(server.local(), ask));
  std::array<std::byte, 64> buf{};
  std::optional<UdpSocket::Received> got;
  for (int i = 0; i < 1000 && !got; ++i) {
    got = server.receive(buf);
    if (!got)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(got.has_value());
  EXPECT_EQ(got->size, 3u);
  EXPECT_EQ(got->from, client.local()); // the answer goes back to whoever asked
  ASSERT_TRUE(
      server.send_to(got->from, std::span<const std::byte>(buf.data(), 2)));
  std::optional<UdpSocket::Received> answer;
  for (int i = 0; i < 1000 && !answer; ++i) {
    answer = client.receive(buf);
    if (!answer)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(answer.has_value());
  EXPECT_EQ(answer->size, 2u);
}

TEST(UdpSocket, ReceiveNeverBlocks) {
  UdpSocket s;
  std::array<std::byte, 16> buf{};
  EXPECT_FALSE(s.receive(buf).has_value());
}

} // namespace
