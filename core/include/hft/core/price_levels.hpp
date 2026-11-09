#pragma once

// PriceLevels: one side of an order book, best price first.

// What a book does all day is find a price near the top and change its
// quantity; inserting or removing a level happens less often, and almost
// always near the top too. The layout follows that access pattern:
//
// prices_  the keys, alone in one array: 8 prices per 64-byte cache line
//          so searching the top 8 levels reads one line
//
// levels_  a 16-byte record per level, 4 per line: quantity, order count
//          and the first order's pool index, which an update touches together
//
// One way is to split every field into its own array; that is right for
// scanning one field, but an update that changes quantity and order count
// would then touch two lines instead of one. Prices are integer ticks; never
// floating point.
//
// Both arrays have a fixed capacity: no allocation, ever. Inserting or
// removing a level at depth d moves the d.. tail of both arrays, which for
// the depths a book uses is cheaper than any pointer-based struct.
//
// Single-threaded: one thread owns a book.

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "hft/core/cache_line.hpp"
#include "hft/core/side.hpp"

namespace hft::core {

template <Side S, std::size_t Capacity = 1024> class PriceLevels {
  static_assert(Capacity > 0);

public:
  static constexpr std::uint32_t kNoOrder =
      std::numeric_limits<std::uint32_t>::max();
  static constexpr std::size_t npos = std::numeric_limits<std::size_t>::max();

  struct Level {
    std::uint64_t quantity = 0;
    std::uint32_t order_count = 0;
    // The queue of orders at this price
    std::uint32_t first_order = kNoOrder;
  };
  static_assert(sizeof(Level) == 16, "four levels per 64-byte cache line");

  [[nodiscard]] static constexpr std::size_t capacity() noexcept {
    return Capacity;
  }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] bool full() const noexcept { return size_ == Capacity; }

  // Depth i, 0 begin the best price.
  [[nodiscard]] std::int64_t price(std::size_t i) const noexcept {
    assert(i < size_);
    return prices_[i];
  }

  [[nodiscard]] Level &level(std::size_t i) noexcept {
    assert(i < size_);
    return levels_[i];
  }

  [[nodiscard]] const Level &level(std::size_t i) const noexcept {
    assert(i < size_);
    return levels_[i];
  }

  [[nodiscard]] std::size_t find(std::int64_t price) const noexcept {
    const std::size_t i = position(price);
    return i < size_ && prices_[i] == price ? i : npos;
  }

  // The depth of `price`, inserting an empty level three if it is missing.
  // npos when the level is missing and the side is full
  [[nodiscard]] std::size_t find_or_insert(std::int64_t price) noexcept {
    const std::size_t i = position(price);
    if (i < size_ && prices_[i] == price)
      return i;
    if (size_ == Capacity)
      return npos;

    std::copy_backward(prices_.begin() + static_cast<std::ptrdiff_t>(i),
                       prices_.begin() + static_cast<std::ptrdiff_t>(size_),
                       prices_.begin() +
                           static_cast<std::ptrdiff_t>(size_ + 1));

    std::copy_backward(levels_.begin() + static_cast<std::ptrdiff_t>(i),
                       levels_.begin() + static_cast<std::ptrdiff_t>(size_),
                       levels_.begin() +
                           static_cast<std::ptrdiff_t>(size_ + 1));

    prices_[i] = price;
    levels_[i] = Level{};
    ++size_;
    return i;
  }

  // removes the level at depth i.
  void erase_at(std::size_t i) noexcept {
    assert(i < size_);

    std::copy(prices_.begin() + static_cast<std::ptrdiff_t>(i + 1),
              prices_.begin() + static_cast<std::ptrdiff_t>(size_),
              prices_.begin() + static_cast<std::ptrdiff_t>(i));

    std::copy(levels_.begin() + static_cast<std::ptrdiff_t>(i + 1),
              levels_.begin() + static_cast<std::ptrdiff_t>(size_),
              levels_.begin() + static_cast<std::ptrdiff_t>(i));

    --size_;
  }

  bool erase(std::int64_t price) noexcept {
    const std::size_t i = find(price);
    if (i == npos) {
      return false;
    }

    erase_at(i);
    return true;
  }

  void clear() noexcept { size_ = 0; }

  // True when price A is better than price B on this side
  [[nodiscard]] static constexpr bool better(std::int64_t a,
                                             std::int64_t b) noexcept {
    return S == Side::buy ? a > b : a < b;
  }

private:
  // prices per line
  static constexpr std::size_t kScan = kCacheLine / sizeof(std::int64_t);

  // The first depth whose price is not better than `price`. Most lookups
  // land in the top few levels, so the first cache line of prices is scanned
  // linearly; deeper prices are found by binary search.
  [[nodiscard]] std::size_t position(std::int64_t price) const noexcept {
    const std::size_t head = std::min(size_, kScan);
    for (std::size_t i = 0; i < head; ++i) {
      if (!better(prices_[i], price)) {
        return i;
      }
    }

    const auto first = prices_.begin() + static_cast<std::ptrdiff_t>(head);
    const auto last = prices_.begin() + static_cast<std::ptrdiff_t>(size_);
    return static_cast<std::size_t>(
        std::partition_point(
            first, last, [price](std::int64_t p) { return better(p, price); }) -
        prices_.begin());
  }

  alignas(kCacheLine) std::array<std::int64_t, Capacity> prices_{};
  alignas(kCacheLine) std::array<Level, Capacity> levels_{};
  std::size_t size_ = 0;
};
} // namespace hft::core
