#include "hft/net/kernel_udp.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <string>
#include <system_error>

#include "hft/common/clock.hpp"

namespace hft::net {

namespace {

[[noreturn]] void throw_errno(const char *what) {
  throw std::system_error(errno, std::generic_category(), what);
}

void set_option(int fd, int level, int name, int value, const char *what) {
  if (setsockopt(fd, level, name, &value, sizeof(value)) != 0)
    throw_errno(what);
}

sockaddr_in to_sockaddr(std::uint32_t addr, std::uint16_t port) {
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(port);
  sa.sin_addr.s_addr = htonl(addr);
  return sa;
}

int open_udp_socket() {
  const int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    throw_errno("socket");
  const int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
    const int err = errno;
    close(fd);
    throw std::system_error(err, std::generic_category(), "fcntl(O_NONBLOCK)");
  }
  return fd;
}

// Room for one timestamp control message.
constexpr std::size_t kControlBytes = 64;

#if defined(__linux__)
constexpr int kStampOption = SO_TIMESTAMPNS; // struct timespec, ns
constexpr int kStampMessage = SCM_TIMESTAMPNS;
#else
constexpr int kStampOption = SO_TIMESTAMP; // struct timeval, µs
constexpr int kStampMessage = SCM_TIMESTAMP;
#endif

std::int64_t stamp_from(msghdr &msg) {
  for (cmsghdr *c = CMSG_FIRSTHDR(&msg); c != nullptr;
       c = CMSG_NXTHDR(&msg, c)) {
    if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != kStampMessage)
      continue;
#if defined(__linux__)
    timespec ts;
    std::memcpy(&ts, CMSG_DATA(c), sizeof(ts));
    return static_cast<std::int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
#else
    timeval tv;
    std::memcpy(&tv, CMSG_DATA(c), sizeof(tv));
    return static_cast<std::int64_t>(tv.tv_sec) * 1'000'000'000 +
           static_cast<std::int64_t>(tv.tv_usec) * 1'000;
#endif
  }
  return 0;
}

} // namespace

struct KernelUdpSource::Slots {
  std::vector<iovec> iov;
  std::vector<sockaddr_in> from;
  std::vector<std::byte> control; // batch * kControlBytes
#if defined(__linux__)
  std::vector<mmsghdr> msgs;
#endif
};

KernelUdpSource::KernelUdpSource(MulticastGroup group, KernelUdpOptions options)
    : options_(options) {
  if (options_.batch == 0 || options_.max_datagram == 0) {
    throw std::invalid_argument(
        "KernelUdpSource needs a positive batch and max_datagram");
  }
  fd_ = open_udp_socket();
  try {
    set_option(fd_, SOL_SOCKET, SO_REUSEADDR, 1, "setsockopt(SO_REUSEADDR)");
    set_option(fd_, SOL_SOCKET, SO_REUSEPORT, 1, "setsockopt(SO_REUSEPORT)");
    if (options_.receive_buffer > 0) {
      set_option(fd_, SOL_SOCKET, SO_RCVBUF, options_.receive_buffer,
                 "setsockopt(SO_RCVBUF)");
    }
    if (options_.kernel_timestamps) {
      set_option(fd_, SOL_SOCKET, kStampOption, 1, "setsockopt(timestamps)");
    }
    // Bind to the group address, not INADDR_ANY: the socket then only sees
    // this group, even when other groups use the same port.
    const sockaddr_in local = to_sockaddr(group.group, group.port);
    if (bind(fd_, reinterpret_cast<const sockaddr *>(&local), sizeof(local)) !=
        0) {
      throw_errno("bind");
    }
    ip_mreq join{};
    join.imr_multiaddr.s_addr = htonl(group.group);
    join.imr_interface.s_addr = htonl(group.interface);
    if (setsockopt(fd_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &join, sizeof(join)) !=
        0) {
      throw_errno("setsockopt(IP_ADD_MEMBERSHIP)");
    }
  } catch (...) {
    close(fd_);
    throw;
  }

  slab_.resize(options_.batch * options_.max_datagram);
  slots_ = std::make_unique<Slots>();
  slots_->iov.resize(options_.batch);
  slots_->from.resize(options_.batch);
  slots_->control.resize(options_.batch * kControlBytes);
  for (std::size_t i = 0; i < options_.batch; ++i) {
    slots_->iov[i] = {slab_.data() + i * options_.max_datagram,
                      options_.max_datagram};
  }
#if defined(__linux__)
  slots_->msgs.resize(options_.batch);
#endif
}

KernelUdpSource::~KernelUdpSource() {
  if (fd_ >= 0)
    close(fd_);
}

std::size_t KernelUdpSource::poll(std::span<Datagram> out) {
  const std::size_t want = std::min(out.size(), options_.batch);
  if (want == 0)
    return 0;
  Slots &s = *slots_;

  auto prepare = [&](msghdr &msg, std::size_t i) {
    msg = {};
    msg.msg_name = &s.from[i];
    msg.msg_namelen = sizeof(sockaddr_in);
    msg.msg_iov = &s.iov[i];
    msg.msg_iovlen = 1;
    msg.msg_control = s.control.data() + i * kControlBytes;
    msg.msg_controllen = kControlBytes;
  };

#if defined(__linux__)
  // One system call for the whole batch.
  for (std::size_t i = 0; i < want; ++i)
    prepare(s.msgs[i].msg_hdr, i);
  const int n = recvmmsg(fd_, s.msgs.data(), static_cast<unsigned>(want),
                         MSG_DONTWAIT, nullptr);
  if (n < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return 0;
    throw_errno("recvmmsg");
  }
  const auto got = static_cast<std::size_t>(n);
#endif
  const std::uint64_t ticks = hft::cycles();

  std::size_t written = 0;
  for (std::size_t i = 0;; ++i) {
#if defined(__linux__)
    if (i >= got)
      break;
    msghdr &msg = s.msgs[i].msg_hdr;
    const std::size_t length = s.msgs[i].msg_len;
#else
    // macOS has no recvmmsg: one recvmsg per datagram.
    if (i >= want)
      break;
    msghdr msg;
    prepare(msg, i);
    const ssize_t r = recvmsg(fd_, &msg, MSG_DONTWAIT);
    if (r < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        break;
      throw_errno("recvmsg");
    }
    const auto length = static_cast<std::size_t>(r);
#endif
    if ((msg.msg_flags & MSG_TRUNC) != 0) {
      ++stats_.truncated;
      continue;
    }
    Datagram &d = out[written++];
    d.payload = {slab_.data() + i * options_.max_datagram, length};
    d.src_addr = ntohl(s.from[i].sin_addr.s_addr);
    d.src_port = ntohs(s.from[i].sin_port);
    d.rx_ticks = ticks;
    d.stamp_ns = options_.kernel_timestamps ? stamp_from(msg) : 0;
    d.stamp_kind =
        d.stamp_ns != 0 ? StampKind::kernel_realtime : StampKind::none;
  }
  stats_.received += written;
  return written;
}

MulticastSender::MulticastSender(MulticastGroup group, SenderOptions options) {
  fd_ = open_udp_socket();
  try {
    const auto ttl = static_cast<unsigned char>(options.ttl);
    if (setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl)) != 0) {
      throw_errno("setsockopt(IP_MULTICAST_TTL)");
    }
    const auto loop = static_cast<unsigned char>(options.loopback ? 1 : 0);
    if (setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop)) !=
        0) {
      throw_errno("setsockopt(IP_MULTICAST_LOOP)");
    }
    if (options.interface != 0) {
      in_addr itf{};
      itf.s_addr = htonl(options.interface);
      if (setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_IF, &itf, sizeof(itf)) !=
          0) {
        throw_errno("setsockopt(IP_MULTICAST_IF)");
      }
    }
    const sockaddr_in to = to_sockaddr(group.group, group.port);
    if (connect(fd_, reinterpret_cast<const sockaddr *>(&to), sizeof(to)) !=
        0) {
      throw_errno("connect");
    }
  } catch (...) {
    close(fd_);
    throw;
  }
}

MulticastSender::~MulticastSender() {
  if (fd_ >= 0)
    close(fd_);
}

bool MulticastSender::send(std::span<const std::byte> payload) {
  const ssize_t r = ::send(fd_, payload.data(), payload.size(), 0);
  if (r >= 0)
    return static_cast<std::size_t>(r) == payload.size();
  if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS ||
      errno == EINTR)
    return false;
  throw_errno("send");
}

} // namespace hft::net
