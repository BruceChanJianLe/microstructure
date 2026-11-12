#pragma once

// MoldUDP64: how ITCH travels over UDP multicast.
//
// One UDP datagram carries a 20-byte header and a run of consecutive message:
//
// offset 0   session  10 bytes  ASCII: names one day's stream
//        10  sequence  8 bytes  the sequence number of the first message
//        18  count     2 bytes  messages in this packet
//        20  blocks             count x (length, 2 bytes; message)
//
// All integer are big endian. Messages are numbered implicitly: the packet's
// second message is sequence + 1, and so on, so a receiver that sees packets
// [10, 13) and then [15, 16) knows exactly which numbers it missed, and can
// ask a re-request server for them. A count of 0 is a heartbeat: no message,
// and `sequence` is the next number to expect, so a lost tail shows up even
// on a quiet feed. A count of 0xFFFF ends the session.
//
// PacketView reads a packet in place
// PacketBuilder writes one.
// Neither allocates!

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "hft/core/byte_reader.hpp"
#include "hft/md/itch.hpp"

namespace hft::md::mold {

using Session = itch::Alpha<10>;

inline constexpr std::size_t kHeaderSize = 20;
inline constexpr std::uint16_t kEndOfSession = 0xFFFF;
// The largest UDP payload that fits one 1500-byte Ethernet frame without IP
// fragmentation: 1500 - 20 (IPv4 header) - 8 (UDP header).
inline constexpr std::size_t kMaxDatagram = 1472;

struct PacketHeader {
  Session session = itch::alpha<10>("");
  // first message's number; the next expected one for a heartbeat
  std::uint64_t sequence = 0;
  std::uint16_t count = 0;

  [[nodiscard]] constexpr bool heartbeat() const noexcept { return count == 0; }
  [[nodiscard]] constexpr bool end_of_session() const noexcept {
    return count == kEndOfSession;
  }
  // The number after this packet's last message.
  [[nodiscard]] constexpr std::uint64_t next() const noexcept {
    return heartbeat() || end_of_session() ? sequence : sequence + count;
  }
};

// Writes a 20-byte header (also the layout of a re-request: session, first
// sequence, count) into out, which must hold kHeaderSize bytes.
constexpr void write_header(const PacketHeader &h,
                            std::span<std::byte, kHeaderSize> out) noexcept {
  itch::detail::store_alpha(out.data(), h.session);
  itch::detail::store_be<8>(out.data() + 10, h.sequence);
  itch::detail::store_be<2>(out.data() + 18, h.count);
}

constexpr PacketHeader
read_header(std::span<const std::byte, kHeaderSize> in) noexcept {
  return {itch::detail::alpha_at<10>(in.data()),
          core::load_be64(in.data() + 10), core::load_be16(in.data() + 18)};
}

class PacketView {
public:
  constexpr explicit PacketView(std::span<const std::byte> datagram) noexcept
      : data_(datagram) {
    if (datagram.size() < kHeaderSize) {
      return;
    }

    header_ = read_header(datagram.first<kHeaderSize>());
    if (header_.heartbeat() || header_.end_of_session()) {
      valid_ = datagram.size() == kHeaderSize;
      return;
    }

    // its numbers would wrap past 2^64
    if (header_.sequence > ~std::uint64_t{0} - header_.count) {
      return;
    }

    core::ByteReader r(datagram.subspan(kHeaderSize));
    for (std::uint16_t i = 0; i < header_.count && !r.failed(); ++i) {
      r.skip(r.be16());
    }

    valid_ = !r.failed() && r.remaining() == 0;
  }

  [[nodiscard]] constexpr bool valid() const noexcept { return valid_; }
  [[nodiscard]] constexpr const PacketHeader &header() const noexcept {
    return header_;
  }

  // Calls f(sequence, message) for each message, in order.
  // Only for a valid() packet.
  template <class F> constexpr void for_each(F &&f) const {
    if (!valid_ || header_.heartbeat() || header_.end_of_session()) {
      return;
    }

    std::size_t at = kHeaderSize;
    for (std::uint16_t i = 0; i < header_.count; ++i) {
      const std::size_t length = core::load_be16(data_.data() + at);
      f(header_.sequence + i, data_.subspan(at + 2, length));
      at += 2 + length;
    }
  }

private:
  std::span<const std::byte> data_;
  PacketHeader header_{};
  bool valid_ = false;
};

// Builds one packet at a time in its own buffer: begin(), add() message until
// one does not fit, finish(), send, begin() again with next_sequence().
class PacketBuilder {
public:
  // max_datagram: the largest packet to build, at most kMaxDatagram.
  constexpr explicit PacketBuilder(
      std::size_t max_datagram = kMaxDatagram) noexcept
      : max_(max_datagram < kMaxDatagram ? max_datagram : kMaxDatagram) {}

  constexpr void begin(const Session &session,
                       std::uint64_t first_sequence) noexcept {
    header_ = {session, first_sequence, 0};
    size_ = kHeaderSize;
  }

  // Appends one message; false (adding nothing) when the packet has no room
  // left for it: finish this one and begin the next.
  constexpr bool add(std::span<const std::byte> message) noexcept {
    if (header_.count == kEndOfSession - 1 || message.size() > 0xFFFF ||
        max_ - size_ < message.size() + 2) {
      return false;
    }

    itch::detail::store_be<2>(buffer_.data() + size_, message.size());
    for (std::size_t i = 0; i < message.size(); ++i) {
      buffer_[size_ + 2 + i] = message[i];
    }
    size_ += 2 + message.size();
    ++header_.count;
    return true;
  }

  // Encodes an ITCH message straight into the packet: false when it does not
  // fit, or when encode() refuses it (a field out of range): if it fails in
  // an empty packet, the message itself is the problem.
  template <class Message>
  constexpr bool add_message(const Message &m) noexcept {
    if (header_.count == kEndOfSession - 1 || max_ - size_ < 2) {
      return false;
    }

    const std::size_t n = itch::encode(
        m, std::span<std::byte>(buffer_).subspan(size_ + 2, max_ - size_ - 2));
    if (n == 0) {
      return false;
    }

    itch::detail::store_be<2>(buffer_.data() + size_, n);
    size_ += 2 + n;
    ++header_.count;
    return true;
  }

  // The finished packet, valid until the next begin().
  [[nodiscard]] constexpr std::span<const std::byte> finish() noexcept {
    write_header(header_, std::span<std::byte, kHeaderSize>(buffer_.data(),
                                                            kHeaderSize));
    return std::span<const std::byte>(buffer_.data(), size_);
  }

  [[nodiscard]] constexpr std::uint16_t count() const noexcept {
    return header_.count;
  }
  [[nodiscard]] constexpr std::uint64_t next_sequence() const noexcept {
    return header_.sequence + header_.count;
  }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }

private:
  std::array<std::byte, kMaxDatagram> buffer_{};
  std::size_t max_;
  std::size_t size_ = kHeaderSize;
  PacketHeader header_{};
};

// A heartbeat (count 0) or end-of-session (count 0xFFFF) packet.
constexpr std::array<std::byte, kHeaderSize>
heartbeat(const Session &session, std::uint64_t next_sequence,
          bool end_of_session = false) noexcept {
  std::array<std::byte, kHeaderSize> out{};
  write_header({session, next_sequence,
                end_of_session ? kEndOfSession : std::uint16_t{0}},
               out);
  return out;
}

} // namespace hft::md::mold
