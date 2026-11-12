#include "hft/md/synthetic_market.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace hft::md {

namespace {

std::uint64_t splitmix64(std::uint64_t &x) noexcept {
  std::uint64_t z = (x += 0x9e3779b97f4a7c15ull);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}

constexpr std::uint64_t rotl(std::uint64_t x, int k) noexcept {
  return (x << k) | (x >> (64 - k));
}

constexpr std::size_t npos = std::numeric_limits<std::size_t>::max();

} // namespace

Rng::Rng(std::uint64_t seed) noexcept {
  for (auto &s : s_) {
    s = splitmix64(seed);
  }
}

std::uint64_t Rng::next() noexcept {
  const std::uint64_t result = rotl(s_[1] * 5, 7) * 9;
  const std::uint64_t t = s_[1] << 17;
  s_[2] ^= s_[0];
  s_[3] ^= s_[1];
  s_[1] ^= s_[2];
  s_[0] ^= s_[3];
  s_[2] ^= t;
  s_[3] = rotl(s_[3], 45);
  return result;
}

SyntheticMarket::SyntheticMarket(Config config)
    : config_(std::move(config)), rng_(config_.seed) {
  if (config_.symbols.empty() || config_.symbols.size() > 65535) {
    throw std::invalid_argument("SyntheticMarket needs 1 to 65535 symbols");
  }

  std::uint16_t locate = 1;
  for (const auto &s : config_.symbols) {
    Instrument in{itch::alpha<8>(s), locate++, config_.start_price, {}};
    in.orders.reserve(config_.max_orders_per_symbol);
    instruments_.push_back(std::move(in));
  }
}

std::size_t SyntheticMarket::live_orders() const noexcept {
  std::size_t n = 0;
  for (const auto &in : instruments_)
    n += in.orders.size();
  return n;
}

std::size_t SyntheticMarket::next(std::span<std::byte> out,
                                  std::uint64_t timestamp) {
  ++messages_;
  if (day_step_ < instruments_.size() + 3) {
    return start_of_day(out, timestamp);
  }

  return order_flow(out, timestamp);
}

// 'O', one Stock Directory per symbol, 'S', 'Q'.
std::size_t SyntheticMarket::start_of_day(std::span<std::byte> out,
                                          std::uint64_t timestamp) {
  const std::size_t step = day_step_++;
  const itch::Header h{0, 0, 0, timestamp};
  if (step == 0) {
    return itch::encode(itch::SystemEvent{h, 'O'}, out);
  }

  if (step <= instruments_.size()) {
    const Instrument &in = instruments_[step - 1];
    itch::StockDirectory d;
    d.header = {0, in.locate, 0, timestamp};
    d.stock = in.symbol;
    d.market_category = 'Q';
    d.financial_status = 'N';
    d.round_lot_size = 100;
    d.round_lots_only = 'N';
    d.issue_classification = 'C';
    d.authenticity = 'P';
    d.short_sale_threshold = 'N';
    d.ipo_flag = 'N';
    d.luld_tier = '1';
    d.etp_flag = 'N';
    d.inverse = 'N';
    return itch::encode(d, out);
  }

  return itch::encode(
      itch::SystemEvent{h, step == instruments_.size() + 1 ? 'S' : 'Q'}, out);
}

std::size_t SyntheticMarket::best(const Instrument &in,
                                  char side) const noexcept {
  std::size_t best_i = npos;
  for (std::size_t i = 0; i < in.orders.size(); ++i) {
    const Live &o = in.orders[i];
    if (o.side != side) {
      continue;
    }

    if (best_i == npos || (side == 'B' ? o.price > in.orders[best_i].price
                                       : o.price < in.orders[best_i].price)) {
      best_i = i;
    }
  }

  return best_i;
}

std::uint32_t SyntheticMarket::price_for(const Instrument &in, char side,
                                         std::int64_t offset) const noexcept {
  const auto tick = static_cast<std::int64_t>(config_.tick);
  const std::size_t other = best(in, side == 'B' ? 'S' : 'B');
  if (side == 'B') {
    std::int64_t p = in.mid - offset;
    if (other != npos) {
      p = std::min<std::int64_t>(p, in.orders[other].price - tick);
    }

    return static_cast<std::uint32_t>(std::max<std::int64_t>(p, tick));
  }

  std::int64_t p = in.mid + offset;
  if (other != npos) {
    p = std::max<std::int64_t>(p, in.orders[other].price + tick);
  }

  return static_cast<std::uint32_t>(p);
}

void SyntheticMarket::remove_at(Instrument &in, std::size_t i) noexcept {
  in.orders[i] = in.orders.back(); // order of the list does not matter
  in.orders.pop_back();
}

std::size_t SyntheticMarket::order_flow(std::span<std::byte> out,
                                        std::uint64_t timestamp) {
  Instrument &in =
      instruments_[rng_.below(static_cast<std::uint32_t>(instruments_.size()))];
  const itch::Header h{0, in.locate, 0, timestamp};
  const auto tick = static_cast<std::int64_t>(config_.tick);

  // The mid drifts by a tick now and then, and never below 100 ticks.
  if (rng_.below(16) == 0) {
    in.mid += rng_.below(2) == 0 ? tick : -tick;
  }

  if (in.mid < 100 * tick) {
    in.mid = 100 * tick;
  }

  // What to do: mostly adds while the book is thin, mostly removals when full.
  const std::uint64_t roll = rng_.below(100);
  const bool full = in.orders.size() >= config_.max_orders_per_symbol;
  const bool empty = in.orders.empty();
  if (empty || (!full && roll < 45)) {
    // Add: bids 1..20 ticks below the mid, asks 1..20 ticks above.
    const char side = rng_.below(2) == 0 ? 'B' : 'S';
    const std::int64_t offset =
        (1 + static_cast<std::int64_t>(rng_.below(20))) * tick;
    const std::uint32_t price = price_for(in, side, offset);
    const auto shares = static_cast<std::uint32_t>(100 * (1 + rng_.below(10)));
    const std::uint64_t ref = next_ref_++;
    in.orders.push_back({ref, price, shares, side});
    return itch::encode(itch::AddOrder{h, ref, side, shares, in.symbol, price},
                        out);
  }
  if (roll < 57) {
    // Execute part or all of the best order on a side.
    const char side = rng_.below(2) == 0 ? 'B' : 'S';
    std::size_t i = best(in, side);
    if (i == npos) {
      i = best(in, side == 'B' ? 'S' : 'B');
    }

    Live &o = in.orders[i];
    const auto shares = static_cast<std::uint32_t>(1 + rng_.below(o.shares));
    const std::size_t n =
        itch::encode(itch::OrderExecuted{h, o.ref, shares, next_match_++}, out);
    o.shares -= shares;
    if (o.shares == 0) {
      remove_at(in, i);
    }

    return n;
  }
  const std::size_t i =
      rng_.below(static_cast<std::uint32_t>(in.orders.size()));
  Live &o = in.orders[i];
  if (roll < 67 && o.shares > 1) {
    // Partial cancel: the order stays with fewer shares.
    const auto shares =
        static_cast<std::uint32_t>(1 + rng_.below(o.shares - 1));
    o.shares -= shares;
    return itch::encode(itch::OrderCancel{h, o.ref, shares}, out);
  }
  if (roll < 90) {
    const std::size_t n = itch::encode(itch::OrderDelete{h, o.ref}, out);
    remove_at(in, i);
    return n;
  }
  // Replace: a new reference, size and price on the same side.
  const std::int64_t offset =
      (1 + static_cast<std::int64_t>(rng_.below(20))) * tick;
  const std::uint32_t price = price_for(in, o.side, offset);
  const auto shares = static_cast<std::uint32_t>(100 * (1 + rng_.below(10)));
  const std::uint64_t ref = next_ref_++;
  const std::size_t n =
      itch::encode(itch::OrderReplace{h, o.ref, ref, shares, price}, out);
  o.ref = ref;
  o.price = price;
  o.shares = shares;
  return n;
}

} // namespace hft::md
