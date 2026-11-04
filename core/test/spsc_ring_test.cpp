#include "hft/core/spsc_ring.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <string>

namespace {

using hft::core::SpscRing;

TEST(SpscRing, PopsInTheOrderPushed) {
  SpscRing<int, 8> ring;
  for (int i = 0; i < 5; ++i) {
    ASSERT_TRUE(ring.try_push(i));
  }
  EXPECT_EQ(ring.size_approx(), 5u);
  for (int i = 0; i < 5; ++i) {
    int out = -1;
    ASSERT_TRUE(ring.try_pop(out));
    EXPECT_EQ(out, i);
  }
  int out = -1;
  EXPECT_FALSE(ring.try_pop(out));
}

TEST(SpscRing, UsesEverySlotAndRefuseWhenFull) {
  SpscRing<int, 4> ring;
  for (int i = 0; i < 4; ++i) {
    ASSERT_TRUE(ring.try_push(i));
  }
  EXPECT_FALSE(ring.try_push(99)); // all four slots are in used
  ASSERT_NE(ring.front(), nullptr);
  ring.pop();
  EXPECT_TRUE(ring.try_push(4));
  EXPECT_EQ(*ring.front(), 1);
}

TEST(SpscRing, FrontReadsInPlaceUntilPop) {
  SpscRing<std::string, 4> ring;
  EXPECT_EQ(ring.front(), nullptr);
  ASSERT_TRUE(ring.try_emplace(std::size_t{3}, 'x'));
  std::string *first = ring.front();
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(*first, "xxx");
  EXPECT_EQ(ring.front(), first); // still there, front() does not consume
  ring.pop();
  EXPECT_EQ(ring.front(), nullptr);
}

TEST(SpscRing, WrapsAroundManyTimes) {
  SpscRing<std::uint64_t, 4> ring;
  for (std::uint64_t i = 0; i < 1000; ++i) {
    ASSERT_TRUE(ring.try_push(i));
    ASSERT_TRUE(ring.try_push(i + 1'000'000));
    std::uint64_t a = 0, b = 0;
    ASSERT_TRUE(ring.try_pop(a));
    ASSERT_TRUE(ring.try_pop(b));
    EXPECT_EQ(a, i);
    EXPECT_EQ(b, i + 1'000'000);
  }
}

TEST(SpscRing, HoldsMoveOnlyTypes) {
  SpscRing<std::unique_ptr<int>, 4> ring;
  ASSERT_TRUE(ring.try_push(std::make_unique<int>(7)));
  std::unique_ptr<int> out;
  ASSERT_TRUE(ring.try_pop(out));
  EXPECT_EQ(*out, 7);
}

struct Counted {
  static inline int alive = 0;
  Counted() { ++alive; }
  Counted(const Counted &) { ++alive; }
  ~Counted() { --alive; }
  Counted &operator=(const Counted &) = default;
};

TEST(SpscRing, DestroyEveryElementExactlyOnce) {
  {
    SpscRing<Counted, 8> ring;
    for (int i = 0; i < 6; ++i) {
      ASSERT_TRUE(ring.try_emplace());
    }
    for (int i = 0; i < 2; ++i) {
      ASSERT_NE(ring.front(), nullptr);
      ring.pop();
    }
    EXPECT_EQ(Counted::alive, 4);
  }
  EXPECT_EQ(Counted::alive, 0); // the destructor destroyed the four left over
}

TEST(SpscRing, keepsTheCounterOnSeparateCacheLines) {
  // The layout is the point of the class: check it cannot silently regress.
  EXPECT_GE(alignof(SpscRing<int, 8>), hft::core::kNoFalseSharing);
  EXPECT_GE(sizeof(SpscRing<int, 8>), 3 * hft::core::kNoFalseSharing);
}

#if !defined(NDEBUG)
TEST(SpscRingDeathTest, PopWithoutAnElementFailsLoudlyInDebugBuilds) {
  SpscRing<int, 4> ring;
  EXPECT_DEATH(ring.pop(), "needs an element");
}
#endif

} // namespace
