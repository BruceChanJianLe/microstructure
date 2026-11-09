#include "hft/core/price_levels.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <vector>

namespace {

using hft::core::PriceLevels;
using hft::core::Side;

template <Side S, std::size_t N>
std::vector<std::int64_t> prices(const PriceLevels<S, N> &side) {
  std::vector<std::int64_t> out;
  out.reserve(side.size()); // prevents reallocation
  for (std::size_t i = 0; i < side.size(); ++i) {
    out.push_back(side.price(i));
  }
  return out;
}

TEST(PriceLevels, BidsAreHighestFirst) {
  PriceLevels<Side::buy, 16> bids;
  for (std::int64_t p : {100, 102, 99, 101}) {
    ASSERT_NE(bids.find_or_insert(p), bids.npos);
  }
  EXPECT_EQ(prices(bids), (std::vector<std::int64_t>{102, 101, 100, 99}));
}

TEST(PriceLevels, AsksAreLowestFirst) {
  PriceLevels<Side::sell, 16> asks;
  for (std::int64_t p : {100, 102, 99, 101}) {
    ASSERT_NE(asks.find_or_insert(p), asks.npos);
  }
  EXPECT_EQ(prices(asks), (std::vector<std::int64_t>{99, 100, 101, 102}));
}

TEST(PriceLevels, LevelDataMovesWithItsPrice) {
  PriceLevels<Side::buy, 16> bids;
  bids.level(bids.find_or_insert(100)).quantity = 10;
  bids.level(bids.find_or_insert(98)).quantity = 30;
  // inserted between: 98 moves down
  bids.level(bids.find_or_insert(99)).quantity = 20;

  EXPECT_EQ(bids.level(bids.find(100)).quantity, 10u);
  EXPECT_EQ(bids.level(bids.find(99)).quantity, 20u);
  EXPECT_EQ(bids.level(bids.find(98)).quantity, 30u);

  // removed at the top the others move up
  ASSERT_TRUE(bids.erase(100));

  EXPECT_EQ(bids.find(99), 0u);
  EXPECT_EQ(bids.level(0).quantity, 20u);
  EXPECT_EQ(bids.level(1).quantity, 30u);
}

TEST(PriceLevels, FindsExistingLevelsWithoutInserting) {
  PriceLevels<Side::sell, 16> asks;
  const auto i = asks.find_or_insert(50);
  asks.level(i).order_count = 3;
  EXPECT_EQ(asks.find_or_insert(50), i);
  EXPECT_EQ(asks.size(), 1u);
  EXPECT_EQ(asks.level(i).order_count, 3u);
  EXPECT_EQ(asks.find(51), asks.npos);
}

TEST(PriceLevels, RefusesANewLevelWhenFull) {
  PriceLevels<Side::buy, 4> bids;
  for (std::int64_t p = 1; p <= 4; ++p) {
    ASSERT_NE(bids.find_or_insert(p), bids.npos);
  }
  EXPECT_TRUE(bids.full());
  EXPECT_EQ(bids.find_or_insert(10), bids.npos);
  // an existing level is still found
  EXPECT_EQ(bids.find_or_insert(3), 1u);
}

// Thousands of random inserts and erases at every depth, checked against
// std::map after every step, on both sides. Deep enough (64 levels) to
// exercise both the linear scan of the first line and the binary search.
template <Side S, class Better> void agrees_with_map() {
  PriceLevels<S, 64> side;
  std::map<std::int64_t, std::uint64_t, Better> reference;
  std::mt19937_64 rng(S == Side::buy ? 1 : 2);
  std::uniform_int_distribution<std::int64_t> price(1000, 1100);
  for (int step = 0; step < 20'000; ++step) {
    const std::int64_t p = price(rng);
    if (rng() % 3 != 0) {
      const auto i = side.find_or_insert(p);
      if (i == side.npos) {
        ASSERT_EQ(reference.size(), 64u);
        ASSERT_FALSE(reference.contains(p));
        continue;
      }
      side.level(i).quantity += 1;
      reference[p] += 1;
    } else {
      ASSERT_EQ(side.erase(p), reference.erase(p) == 1);
    }
    ASSERT_EQ(side.size(), reference.size());
    std::size_t depth = 0;
    for (const auto &[ref_price, ref_qty] : reference) {
      ASSERT_EQ(side.price(depth), ref_price)
          << "depth " << depth << " at step " << step;
      ASSERT_EQ(side.level(depth).quantity, ref_qty);
      ++depth;
    }
  }
}

TEST(PriceLevels, BidsAgreeWithStdMap) {
  agrees_with_map<Side::buy, std::greater<>>();
}

TEST(PriceLevels, AsksAgreeWithStdMap) {
  agrees_with_map<Side::sell, std::less<>>();
}

} // namespace
