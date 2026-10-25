#pragma once

// The datagram the receive-path benchmark sends.

// Each message carries a sequence number (to count loss and reordering) and
// the sender's clocks at the moment of sending, so a receiver on the same
// host can compute one-way latency without any clock synchronisation.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace hft::net {

struct BenchMessage {
  static constexpr std::uint64_t kMagic = 0x48465442454e4348; // "HFTBENCH"
  std::uint64_t magic = kMagic;
  std::uint64_t seq = 0;
  // hft::steady_ns() just before send()
  std::int64_t sent_steady_ns = 0;
  // CLOCK_REALTIME, comparable with kernel RX stamps
  std::int64_t sent_realtime_ns = 0;
};

// Writes `message` at the start of `buffer` (which may be larger: padding).
inline void encode(const BenchMessage &message,
                   std::span<std::byte> buffer) noexcept {
  if (buffer.size() >= sizeof(message))
    std::memcpy(buffer.data(), &message, sizeof(message));
}

// Reads a BenchMessage, or nothing when the payload is not one.
[[nodiscard]] inline std::optional<BenchMessage>
decode(std::span<const std::byte> payload) noexcept {
  BenchMessage message;
  if (payload.size() < sizeof(message))
    return std::nullopt;
  std::memcpy(&message, payload.data(), sizeof(message));
  if (message.magic != BenchMessage::kMagic)
    return std::nullopt;
  return message;
}

} // namespace hft::net
