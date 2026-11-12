#pragma once

// Reading binary message in place, without allocating.
//
// Market data arrives as bytes in a receive buffer (a socket slab, a DPDK
// mbuf, an AF_XDP frame). Decoding it must not copy the message, allocate,
// or read one byte past the end, however the bytes were damaged on the way.
//
// load_le32(p), load_be16(n), ...  one field at a fixed offset, for
//                                  fixed-layout formats such as SBE;
//                                  the caller checked the size
//
// ByteReader                       a cursor for variable layouts: every
//                                  read is bounds-checked, and a short
//                                  read sets a sticky failed() flag
//
// Sticky failure means a decoder reads all its fields and check once, like
// a stream's fail bit, with no branch per field: after a failure every read
// returns 0 and bytes() returns an empty span, so nothing past the end is
// ever touched. Values read before checking failed() are not to be trusted.
//
// Fields are assmbled byte by byte with shifts, which needs no alignment
// (wire data rarely is aligned), cannot violate aliasing rules, and works in
// constant expressions. GCC and Clang turn iot into a single load, plus a
// byte swap where the byte orders differ.

#include <cstddef>
#include <cstdint>
#include <span>

namespace hft::core {

namespace detail {

template <class T, std::size_t N = sizeof(T)>
constexpr T load_le(const std::byte *p) noexcept {
  static_assert(N <= sizeof(T));
  T value = 0;
  for (std::size_t i = 0; i < N; ++i) {
    value |= static_cast<T>(std::to_integer<T>(p[i]) << (8 * i));
  }
  return value;
}

template <class T, std::size_t N = sizeof(T)>
constexpr T load_be(const std::byte *p) noexcept {
  static_assert(N <= sizeof(T));
  T value = 0;
  for (std::size_t i = 0; i < N; ++i) {
    value = static_cast<T>((value << 8) | std::to_integer<T>(p[i]));
  }
  return value;
}

} // namespace detail

constexpr std::uint16_t load_le16(const std::byte *p) noexcept {
  return detail::load_le<std::uint16_t>(p);
}
constexpr std::uint32_t load_le32(const std::byte *p) noexcept {
  return detail::load_le<std::uint32_t>(p);
}
constexpr std::uint64_t load_le64(const std::byte *p) noexcept {
  return detail::load_le<std::uint64_t>(p);
}

constexpr std::uint16_t load_be16(const std::byte *p) noexcept {
  return detail::load_be<std::uint16_t>(p);
}
constexpr std::uint32_t load_be32(const std::byte *p) noexcept {
  return detail::load_be<std::uint32_t>(p);
}
constexpr std::uint64_t load_be64(const std::byte *p) noexcept {
  return detail::load_be<std::uint64_t>(p);
}
// Six bytes, big endian: an ITCH timestamp (nanoseconds since midnight).
constexpr std::uint64_t load_be48(const std::byte *p) noexcept {
  return detail::load_be<std::uint64_t, 6>(p);
}

class ByteReader {
  // The helpers comes first: Clang can only use a member template in a
  // constant experssion once its definition has been seen.

  // Advances by n if n bytes remain. Compares against what remains, never
  // pos_ + n against the size: a length from the wire could make that wrap.
  constexpr bool take(std::size_t n) noexcept {
    if (failed_ || n > remaining()) {
      failed_ = true;
      return false;
    }
    pos_ += n;
    return true;
  }

  template <class T, std::size_t N = sizeof(T)>
  constexpr T read(bool big_endian) noexcept {
    if (!take(N)) {
      return 0;
    }
    const std::byte *p = data_.data() + (pos_ - N);
    return big_endian ? detail::load_be<T, N>(p) : detail::load_le<T, N>(p);
  }

public:
  constexpr explicit ByteReader(std::span<const std::byte> data) noexcept
      : data_(data) {}

  constexpr std::uint8_t u8() noexcept { return read<std::uint8_t>(false); }
  constexpr std::uint16_t le16() noexcept { return read<std::uint16_t>(false); }
  constexpr std::uint32_t le32() noexcept { return read<std::uint32_t>(false); }
  constexpr std::uint64_t le64() noexcept { return read<std::uint64_t>(false); }
  constexpr std::uint16_t be16() noexcept { return read<std::uint16_t>(true); }
  constexpr std::uint32_t be32() noexcept { return read<std::uint32_t>(true); }
  constexpr std::uint64_t be64() noexcept { return read<std::uint64_t>(true); }
  constexpr std::uint64_t be48() noexcept {
    return read<std::uint64_t, 6>(true);
  }

  // The next n bytes as a view into the input (nothing is copied) or an
  // empty span and failed() when fewer than n remain.
  constexpr std::span<const std::byte> bytes(std::size_t n) noexcept {
    if (!take(n)) {
      return {};
    }
    return data_.subspan(pos_ - n, n);
  }

  // Skips n bytes; false (and failed()) when fewer than n remain
  constexpr bool skip(std::size_t n) noexcept { return take(n); }

  [[nodiscard]] constexpr bool failed() const noexcept { return failed_; }
  [[nodiscard]] constexpr std::size_t offset() const noexcept { return pos_; }
  [[nodiscard]] constexpr std::size_t remaining() const noexcept {
    return data_.size() - pos_;
  }

private:
  std::span<const std::byte> data_;
  std::size_t pos_ = 0;
  bool failed_ = false;
};

} // namespace hft::core
