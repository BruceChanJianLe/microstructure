#pragma once

// UdpSocket: a plain, non-blocking unicast UDP socket.
//
// MoldUDP64 recover is a unicast conversation off the multicast fast path: a
// receiver sends a re-request to the publisher's server and the answer comes
// back to the same socket. DPDK and AF_XDP (which not explored at the moment)
// sources only see their multicast group, so this stays a kernel socket
// whatever backend carries the feeds.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace hft::net {

struct Endpoint {
  std::uint32_t addr = 0;
  std::uint16_t port = 0;
  friend constexpr bool operator==(const Endpoint &,
                                   const Endpoint &) = default;
};

class UdpSocket {
public:
  explicit UdpSocket(Endpoint local = {0x7f000001, 0});
  ~UdpSocket();
  UdpSocket(const UdpSocket &) = delete;
  UdpSocket &operator=(const UdpSocket &) = delete;

  [[nodiscard]] Endpoint local() const noexcept { return local_; }

  // Sends one datagram
  // False when the kernel refused it for now.
  bool send_to(Endpoint to, std::span<const std::byte> payload) noexcept;

  // One waiting datagram into `buffer`, or nothing; never blocks. A datagram
  // longer then the buffer is cut, and its length is returned as the buffer's.
  struct Received {
    std::size_t size;
    Endpoint from;
  };

  std::optional<Received> receive(std::span<std::byte> buffer) noexcept;

private:
  int fd_ = -1;
  Endpoint local_;
};

} // namespace hft::net
