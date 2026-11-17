#include "hft/net/udp_socket.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <system_error>

namespace hft::net {

namespace {

sockaddr_in to_sockaddr(Endpoint e) noexcept {
  sockaddr_in a{};
  // socket internet -> sin
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(e.addr);
  a.sin_port = htons(e.port);
  return a;
}

[[noreturn]] void fail(const char *what) {
  throw std::system_error(errno, std::generic_category(), what);
}

} // namespace

UdpSocket::UdpSocket(Endpoint local) {
  fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd_ < 0) {
    fail("socket");
  }

  ::fcntl(fd_, F_SETFD, FD_CLOEXEC);
  if (::fcntl(fd_, F_SETFL, ::fcntl(fd_, F_GETFL, 0) | O_NONBLOCK) != 0) {
    ::close(fd_);
    fail("fcntl(O_NONBLOCK)");
  }

  sockaddr_in a = to_sockaddr(local);
  if (::bind(fd_, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0) {
    const int error = errno;
    ::close(fd_);
    throw std::system_error(error, std::generic_category(), "bind");
  }

  socklen_t len = sizeof(a);
  ::getsockname(fd_, reinterpret_cast<sockaddr *>(&a), &len);
  local_ = {ntohl(a.sin_addr.s_addr), ntohs(a.sin_port)};
}

UdpSocket::~UdpSocket() {
  if (fd_ >= 0) {
    ::close(fd_);
  }
}

bool UdpSocket::send_to(Endpoint to,
                        std::span<const std::byte> payload) noexcept {
  const sockaddr_in a = to_sockaddr(to);
  return ::sendto(fd_, payload.data(), payload.size(), 0,
                  reinterpret_cast<const sockaddr *>(&a),
                  sizeof(a)) == static_cast<ssize_t>(payload.size());
}

std::optional<UdpSocket::Received>
UdpSocket::receive(std::span<std::byte> buffer) noexcept {
  sockaddr_in from{};
  socklen_t len = sizeof(from);
  const ssize_t n = ::recvfrom(fd_, buffer.data(), buffer.size(), 0,
                               reinterpret_cast<sockaddr *>(&from), &len);
  if (n < 0) {
    return std::nullopt;
  }
  return Received{static_cast<std::size_t>(n),
                  {ntohl(from.sin_addr.s_addr), ntohs(from.sin_port)}};
}

} // namespace hft::net
