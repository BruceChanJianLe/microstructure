#include "hft/common/clock.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <thread>

namespace {
TEST(SteadyNs, NeverGoesBackwards) {
  std::int64_t prev = hft::steady_ns();
  for (int i = 0; i < 100'000; ++i) {
    const std::int64_t curr = hft::steady_ns();
    ASSERT_GE(curr, prev);
    prev = curr;
  }
}

TEST(Cycles, NeverGoBackwardsOnOneThread) {
  if (!hft::kHasCycleCounter) {
    GTEST_SKIP() << "no cycle counter on this architecture!";
  }

  std::uint64_t prev = hft::cycles();
  for (int i = 0; i < 100'000; ++i) {
    const std::uint64_t curr = hft::cycles();
    ASSERT_GE(curr, prev);
    prev = curr;
  }
}

TEST(CycleClock, FromHzConvertsTicksToNanoseconds) {
  const auto clock = hft::CycleClock::from_hz(2.5e9); // a 2.5GHz TSC
  EXPECT_DOUBLE_EQ(clock.ticks_per_ns(), 2.5);
  EXPECT_DOUBLE_EQ(clock.to_ns(2'500), 1'000.0);
  EXPECT_DOUBLE_EQ(clock.ns_per_tick(), 0.4);
}

TEST(CycleClock, FromHzRejectsNonPositiveRates) {
  EXPECT_THROW((void)hft::CycleClock::from_hz(0.0), std::invalid_argument);
  EXPECT_THROW((void)hft::CycleClock::from_hz(-1.0), std::invalid_argument);
}

TEST(CycleClock, CalibrationRejectsNonPositiveWindow) {
  if (!hft::kHasCycleCounter) {
    GTEST_SKIP() << "no cycle counter on this architecture!";
  }

  EXPECT_THROW((void)hft::CycleClock::calibrate(std::chrono::nanoseconds(0)),
               std::invalid_argument);
}

TEST(CycleClock, CalibrationAgreesWithReportedRate) {
  const std::uint64_t reported = hft::reported_cycle_hz();
  if (reported == 0) {
    GTEST_SKIP() << "hardware does not report its counter rate (e.g. x86-64)";
  }

  const auto clock = hft::CycleClock::calibrate(std::chrono::milliseconds(100));
  const double error = std::abs(clock.hz() - static_cast<double>(reported)) /
                       static_cast<double>(reported);
  EXPECT_LT(error, 0.01) << "calibrate " << clock.hz() << " Hz, reported "
                         << reported;
}

TEST(CycleClock, MeasuresASleepLikeSteadyClockDoes) {
  if (!hft::kHasCycleCounter) {
    GTEST_SKIP() << "no cycle counter on this architecture";
  }

  const auto clock = hft::CycleClock::calibrate(std::chrono::milliseconds(50));
  const std::int64_t ns0 = hft::steady_ns();
  const std::uint64_t t0 = hft::cycles();
  // note on centering around the sleep
  // ns0 ─┐
  // t0  ─┼─┐
  //      │ │  sleep
  // t1  ─┼─┘
  // ns1 ─┘
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  const std::uint64_t t1 = hft::cycles();
  const std::int64_t ns1 = hft::steady_ns();

  const double by_cycles = clock.to_ns(t1 - t0);
  const auto by_steady = static_cast<double>(ns1 - ns0);
  EXPECT_NEAR(by_cycles, by_steady, 0.05 * by_steady);
}
} // namespace
