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
  std::uint64_t shares = 0;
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
  // `shares` more at `price`, from one new order. False when the side already
  // has Depth levels and this price is not one of them
  bool add(core::Side side, std::int64_t price, std::uint32_t shares) noexcept {
    return side == core::Side::buy ? change(bids_, side, price, shares, 1)
                                   : change(asks_, side, price, shares, 1);
  }

  // `shares` fewer at `price`; order_gone: the oder left the level.
  // False when there is no such level or it has fewer shares (the caller's
  // bookkeeping is broken: count it, the book is unchange).
  bool remove(core::Side side, std::int64_t price, std::uint32_t shares,
              bool order_gone) noexcept {
    const std::int64_t d = -static_cast<std::int64_t>(shares);
    const int dc = order_gone ? -1 : 0;
    return side == core::Side::buy ? change(bids_, side, price, d, dc)
                                   : change(asks_, side, price, d, dc);
  }

  [[nodiscard]] Bbo bbo() const noexcept {
    Bbo b;

    if (!bids_.empty()) {
      b.bid = {bids_.price(0), bids_.level(0).quantity};
    }

    if (!asks_.empty()) {
      b.ask = {asks_.price(0), asks_.level(0).quantity};
    }

    return b;
  }

  [[nodiscard]] std::uint64_t digest() const noexcept { return digest_; }

  // FNV-1a 64 over the levels, bids best first then asks best first, each
  // level as price (8 bytes), shares (8) and orders (4), little endian, with
  // eight 0xff bytes after each side.
  [[nodiscard]] std::uint64_t full_digest() const noexcept {
    std::uint64_t h = 0xcbf29ce484222325ull;
    const auto mix = [&h](std::uint64_t v, int bytes) {
      for (int i = 0; i < bytes; ++i) {
        h ^= (v >> (8 * i)) & 0xff;
        h *= 0x100000001b3ull;
      }
    };

    const auto side = [&](const auto &levels) {
      for (std::size_t i = 0; i < levels.size(); ++i) {
        mix(static_cast<std::uint64_t>(levels.price(i)), 8);
        mix(levels.level(i).quantity, 8);
        mix(levels.level(i).order_count, 4);
      }
      mix(~0ull, 8);
    };

    side(bids_);
    side(asks_);
    return h;
  }

  [[nodiscard]] const core::PriceLevels<core::Side::buy, Depth> &
  bids() const noexcept {
    return bids_;
  }
  [[nodiscard]] const core::PriceLevels<core::Side::sell, Depth> &
  asks() const noexcept {
    return asks_;
  }

  void clear() noexcept {
    bids_.clear();
    asks_.clear();
    digest_ = 0;
  }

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

    auto &lv = levels.level(i);
    if ((d_shares < 0 && lv.quantity < static_cast<std::uint64_t>(-d_shares)) ||
        (d_orders < 0 && lv.order_count == 0)) {
      return false;
    }

    if (lv.order_count != 0) {
      digest_ -= detail::level_term(side, price, lv.quantity, lv.order_count);
    }

    lv.quantity = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(lv.quantity) + d_shares);
    lv.order_count = static_cast<std::uint32_t>(
        static_cast<std::int64_t>(lv.order_count) + d_orders);
    if (lv.order_count == 0) {
      levels.erase_at(i);
    } else {
      digest_ += detail::level_term(side, price, lv.quantity, lv.order_count);
    }

    return true;
  }

  core::PriceLevels<core::Side::buy, Depth> bids_;
  core::PriceLevels<core::Side::sell, Depth> asks_;
  std::uint64_t digest_ = 0;
};

} // namespace hft::md
