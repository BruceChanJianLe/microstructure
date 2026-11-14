#pragma once

// Book: one instrument's displayed order book, by price level.
//
// ITCH reports individual orders (market by order); a strategy mostly wants
// the levels they add up to (market by price) and above all the best of each
// side (BBO). A level keeps the total shares and the number of orders at one
// price, on stack/core's Pricelevels: best price first, fixed capacity, no
// allocation.
//
// The book also keeps a 64-bit digest of its state, updaetd in O(1) at every
// level change: the sum, modulo 2^64, of a hash of each level's (side, price,
// shares, orders). Two feed handlers that applied the same messages have the
// same digest whatever order their levels changed in, so comparing digests at
// the same sequence number checks them against each other. full_digest()
// hashes a cononical serialisation instead, for snapshots.

#include <cstddef>
#include <cstdint>

#include "hft/core/price_levels.hpp"
#include "hft/core/side.hpp"

namespace hft::md {

struct Quote {
  std::int64_t price = 0;
  std::int64_t shares = 0;
  friend constexpr bool operator==(const Quote &, const Quote &) = default;
};

// Best Bid and Offer
struct Bbo {
  Quote bid;
  Quote ask;
  friend constexpr bool operator==(const Bbo &, const Bbo &) = default;
  // Both sides present and the best bid at or above the best ask
  [[nodiscard]] constexpr bool crossed_or_locked() const noexcept {
    return bid.shares != 0 && ask.shares != 0 && bid.price >= ask.price;
  }
};

namespace detail {

constexpr std::uint64_t splitmix64(std::uint64_t x) noexcept {
  x += 0x9e3779b97f4a7c15ull;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
  return x ^ (x >> 31);
}

// One level's contribution to the digest.
constexpr std::uint64_t level_term(core::Side side, std::int64_t price,
                                   std::uint64_t shares,
                                   std::uint32_t orders) noexcept {
  std::uint64_t h = splitmix64(side == core::Side::buy ? 0 : 1);
  h = splitmix64(h ^ static_cast<std::uint64_t>(price));
  h = splitmix64(h ^ shares);
  return splitmix64(h ^ orders);
}

} // namespace detail

template <std::size_t Depth = 256> class Book {
public:
private:
  template <class Levels>
  bool change(Levels &levels, core::Side side, std::int64_t price,
              std::int64_t d_shares, int d_orders) noexcept {
    std::size_t i;
    if (d_orders > 0) {
      i = levels.find_or_insert(price);
      if (i == Levels::npos) {
        return false;
      }
    } else {
      i = levels.find(price);
      if (i == Levels::npos) {
        return false;
      }
    }

    auto& lv = levels.level(i);
    if ((d_shares < 0 && lv.quantity < static_cast<std::uint64_t>(-d_shares)) ||
        (d_orders < 0 && lv.order_count == 0)) {
      return false;
    }
  }
};

} // namespace hft::md
