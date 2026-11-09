#include "hft/core/byte_reader.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using hft::core::ByteReader;

template <std::size_t N>
constexpr std::array<std::byte, N> bytes_of(const std::uint8_t (&values)[N]) {
  std::array<std::byte, N> out{};
  for (std::size_t i = 0; i < N; ++i) {
    out[i] = std::byte{values[i]};
  }
  return out;
}

constexpr auto kEight =
    bytes_of({0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});

TEST(ByteReader, ReadsEveryWidthInBothByteOrder) {
  EXPECT_EQ(ByteReader(kEight).u8(), 0x01u);
  EXPECT_EQ(ByteReader(kEight).le16(), 0x0201u);
  EXPECT_EQ(ByteReader(kEight).be16(), 0x0102u);
  EXPECT_EQ(ByteReader(kEight).le32(), 0x04030201u);
  EXPECT_EQ(ByteReader(kEight).be32(), 0x01020304u);
  EXPECT_EQ(ByteReader(kEight).le64(), 0x0807060504030201ull);
  EXPECT_EQ(ByteReader(kEight).be64(), 0x0102030405060708ull);
}

TEST(ByteReader, FixedOffsetLoadsMatchTheReader) {
  EXPECT_EQ(hft::core::load_le32(kEight.data() + 4), 0x08070605u);
  EXPECT_EQ(hft::core::load_be16(kEight.data() + 6), 0x0708u);
}

TEST(ByteReader, AdvancesThroughTheInput) {
  ByteReader r(kEight);
  EXPECT_EQ(r.be16(), 0x0102u);
  EXPECT_EQ(r.offset(), 2u); // verify internal index is at 2
  EXPECT_TRUE(r.skip(2));
  EXPECT_EQ(r.le32(), 0x08070605u);
  EXPECT_EQ(r.remaining(), 0u);
  EXPECT_FALSE(r.failed());
}

TEST(ByteReader, ExactlyEnoughIsEnough) {
  ByteReader r(kEight);
  EXPECT_EQ(r.bytes(8).size(), 8u);
  EXPECT_FALSE(r.failed());
  ByteReader empty(std::span<const std::byte>{});
  EXPECT_TRUE(empty.skip(0)); // zero bytes always fit
  EXPECT_EQ(empty.u8(), 0u);
  EXPECT_TRUE(empty.failed());
}

TEST(ByteReader, BytesAreAViewIntoTheInputNotACopy) {
  ByteReader r(kEight);
  r.skip(3);
  const auto payload = r.bytes(4);
  EXPECT_EQ(payload.data(), kEight.data() + 3); // pointer test, in C++
}

TEST(ByteReader, AHugeLengthFromTheWireCannotWrapTheBoundsCheck) {
  ByteReader r(kEight);
  r.skip(4);
  EXPECT_TRUE(r.bytes(SIZE_MAX).empty());
  EXPECT_TRUE(r.failed());
}

TEST(ByteReader, WorksInConstantExpressions) {
  constexpr auto value = [] {
    ByteReader r(kEight);
    r.skip(1);
    return r.be16();
  }();
  static_assert(value == 0x0203);
  SUCCEED();
}

// Message loop, in C++: messages are [type u8][length le16][payload].
// The loop stops at the first incomplete message and reports how far it got,
// so the caller keeps the unparsed tail for the next receive.
struct Message {
  std::uint8_t type;
  std::span<const std::byte> payload;
};

std::size_t parse_messages(std::span<const std::byte> buffer,
                           std::vector<Message> &out) {
  std::size_t consumed = 0;
  ByteReader r(buffer);
  for (;;) {
    const std::uint8_t type = r.u8();
    const std::uint16_t length = r.le16();
    const auto payload = r.bytes(length);
    // Incomplete: wait for more bytes
    if (r.failed()) {
      break;
    }
    out.push_back({type, payload});
    consumed = r.offset();
  }
  return consumed;
}

std::vector<std::byte>
stream(const std::vector<std::pair<std::uint8_t, std::string>> &messages) {
  std::vector<std::byte> out;
  for (const auto &[type, text] : messages) {
    out.push_back(std::byte{type});
    out.push_back(std::byte{static_cast<std::uint8_t>(text.size() & 0xFF)});
    out.push_back(std::byte{static_cast<std::uint8_t>(text.size() >> 8)});
    for (char c : text) {
      out.push_back(std::byte{static_cast<std::uint8_t>(c)});
    }
  }
  return out;
}

TEST(ByteReader, ParsesAStreamOfMessagesInPlace) {
  const auto buffer = stream({{1, "add"}, {2, "cancel"}, {3, ""}});
  std::vector<Message> got;
  EXPECT_EQ(parse_messages(buffer, got), buffer.size());
  ASSERT_EQ(got.size(), 3u);
  EXPECT_EQ(got[1].type, 2u);
  EXPECT_EQ(std::string(reinterpret_cast<const char *>(got[1].payload.data()),
                        got[1].payload.size()),
            "cancel");
  EXPECT_EQ(got[1].payload.data(),
            buffer.data() + 9); // inside the receive buffer
}

TEST(ByteReader, StopsAtATruncatedMessageAndReportsWhatWasConsumed) {
  auto buffer = stream({{1, "add"}, {2, "cancel"}});
  const std::size_t complete = buffer.size() - 9; // the first message only
  buffer.resize(buffer.size() - 2);               // the second lost its tail
  std::vector<Message> got;
  EXPECT_EQ(parse_messages(buffer, got), complete);
  EXPECT_EQ(got.size(), 1u);
}

} // namespace
