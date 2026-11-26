#include "hft/common/measure.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <thread>

namespace {

TEST(TimeCalls, WarmsUpThenKeepsOneSamplePerCall) {
  int calls = 0;
  const auto s =
      hft::time_calls([&] { ++calls; }, {.samples = 500, .warmup = 50});
  EXPECT_EQ(calls, 550);
  EXPECT_EQ(s.count, 500u);
  EXPECT_EQ(s.dropped, 0u);
}

TEST(TimeCalls, AcceptsFunctionsThatReturnValues) {
  int calls = 0;
  const auto s = hft::time_calls([&] { return ++calls * 2; },
                                 {.samples = 10, .warmup = 0});
  EXPECT_EQ(calls, 10);
  EXPECT_EQ(s.count, 10u);
}

TEST(TimeCalls, MeasuresRealDurations) {
  using namespace std::chrono_literals;
  const auto s = hft::time_calls([] { std::this_thread::sleep_for(1ms); },
                                 {.samples = 5, .warmup = 0});
  EXPECT_GE(s.min, 1'000'000) << "a 1 ms sleep cannot take less than 1 ms";
  EXPECT_LE(s.min, s.p50);
  EXPECT_LE(s.p50, s.max);
}

} // namespace
