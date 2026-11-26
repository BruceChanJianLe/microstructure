#pragma once

// SyntheticMarket: a deterministic, consistent ITCH message stream.
//
// Something has to publish market data for the feed handler to read. A
// replayed exchange file is the real thing, but large and not ours to ship;
// this generator makes a plausible day for a handful of instruments:
//
// start of day  System Event 'O' (start of message), a Stock Directory per
//               symbol (giving it locate 1, 2, ...), then 'S' and 'Q'
//               (system and market hours open)
//
// order flow    adds around a mid price that random-walks in ticks, bids
//               below it and asks above, and never at or through the
//               other side's best price, so the book is never locked or crossed
//               executions against the best price, partial cancels, deletes
//               and replaces of live orders
//
// It is consistent by construction: every execution, cancel, delete or
// replace names a live order with enough shares, so a correct book builder
// applies the whole stream without a single error. It is deterministic: the
// same seed gives the same bytes on every platform, because it uses its own
// integer random number generator (std:: distributions differ between
// standard libraries)

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "hft/md/itch.hpp"

namespace hft::md {

// xoshiro256**: small, fast and the same everywhere. Seeded with splitmix64.
class Rng {
public:
  explicit Rng(std::uint64_t seed) noexcept;
  std::uint64_t next() noexcept;
  std::uint32_t below(std::uint32_t n) noexcept {
    return static_cast<std::uint32_t>(((next() >> 32) * n) >> 32);
  }

private:
  std::uint64_t s_[4];
};

class SyntheticMarket {
public:
  struct Config {
    std::vector<std::string> symbols = {"AAPL", "MSFT", "NVDA", "AMZN"};
    std::uint64_t seed = 1;
    std::uint32_t start_price = 1'000'000; // Price(4): $100.0000
    std::uint32_t tick = 100;              // $0.01
    std::uint32_t max_orders_per_symbol = 500;
  };

  explicit SyntheticMarket(Config config);

  // Writes the next message, stamped `timestamp` (ns since midnight), at the
  // start of `out` (at least 64 bytes) and returns its length.
  std::size_t next(std::span<std::byte> out, std::uint64_t timestamp);

  [[nodiscard]] std::uint64_t messages() const noexcept { return messages_; }
  [[nodiscard]] std::size_t live_orders() const noexcept;

private:
  struct Live {
    std::uint64_t ref;
    std::uint32_t price;
    std::uint32_t shares;
    char side;
  };

  struct Instrument {
    itch::Symbol symbol;
    std::uint16_t locate;
    std::int64_t mid; // Price(4)
    std::vector<Live> orders;
  };

  std::size_t start_of_day(std::span<std::byte> out, std::uint64_t timestamp);
  std::size_t order_flow(std::span<std::byte> out, std::uint64_t timestamp);
  // index of the best order on a side, or npos
  std::size_t best(const Instrument &in, char side) const noexcept;
  // A price `offset` from the mid on `side`, kept off the other side's best.
  std::uint32_t price_for(const Instrument &in, char side,
                          std::int64_t offset) const noexcept;
  void remove_at(Instrument &in, std::size_t i) noexcept;

  Config config_;
  Rng rng_;
  std::vector<Instrument> instruments_;
  std::uint64_t next_ref_ = 1;
  std::uint64_t next_match_ = 1;
  std::uint64_t messages_ = 0;
  std::size_t day_step_ = 0; // progress through the start of day
};
} // namespace hft::md
