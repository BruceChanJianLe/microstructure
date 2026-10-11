#include "hft/common/latency.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace {
std::vector<std::int64_t> one_to(std::int64_t n) {
  std::vector<std::int64_t> v(static_cast<std::size_t>(n));
  std::iota(v.begin(), v.end(), 1);
  return v;
}

TEST(Percentile, UsesNearestRank) {
  const auto v = one_to(10); // 1..10
  EXPECT_EQ(hft::percentile(v, 0.0), 1);
  EXPECT_EQ(hft::percentile(v, 10.0), 1);
  EXPECT_EQ(hft::percentile(v, 11.0), 2);
  EXPECT_EQ(hft::percentile(v, 50.0), 5);
  EXPECT_EQ(hft::percentile(v, 90.0), 9);
  EXPECT_EQ(hft::percentile(v, 99.0), 10);
  EXPECT_EQ(hft::percentile(v, 100.0), 10);
}

TEST(Percentile, HandlesValuesWithoutExactBinaryForm) {
  const auto v = one_to(1000);
  EXPECT_EQ(hft::percentile(v, 99.9), 999); // not 1000
  EXPECT_EQ(hft::percentile(v, 99.0), 990);
}

TEST(Percentile, RejectsBadInput) {
  const std::vector<std::int64_t> empty;
  EXPECT_THROW((void)hft::percentile(empty, 50.0), std::invalid_argument);
  const auto v = one_to(3);
  EXPECT_THROW((void)hft::percentile(v, -1.0), std::invalid_argument);
  EXPECT_THROW((void)hft::percentile(v, 100.5), std::invalid_argument);
}

TEST(LatencyRecorder, SummarizesSamples) {
  hft::LatencyRecorder recorder(1000);
  for (std::int64_t v = 1000; v >= 1; --v) { // unsorted on purpose
    recorder.record(v);
  }

  const auto s = recorder.summarize();
  EXPECT_EQ(s.count, 1000u);
  EXPECT_EQ(s.dropped, 0u);
  EXPECT_EQ(s.min, 1);
  EXPECT_EQ(s.p50, 500);
  EXPECT_EQ(s.p90, 900);
  EXPECT_EQ(s.p99, 990);
  EXPECT_EQ(s.p999, 999);
  EXPECT_EQ(s.max, 1000);
  EXPECT_DOUBLE_EQ(s.mean, 500.5);
}

TEST(LatencyRecorder, CountsDropsInsteadOfGrowing) {
  hft::LatencyRecorder recorder(4);
  const auto *storage = recorder.samples().data();
  for (int i = 0; i < 10; ++i) {
    recorder.record(i);
  }

  EXPECT_EQ(recorder.count(), 4u);
  EXPECT_EQ(recorder.dropped(), 6u);
  EXPECT_EQ(recorder.samples().data(), storage)
      << "record() must not reallocate";
}

TEST(LatencyRecorder, EmptySummaryIsZero) {
  hft::LatencyRecorder recorder(8);
  const auto s = recorder.summarize();
  EXPECT_EQ(s.count, 0u);
  EXPECT_EQ(s.p99, 0);
}

TEST(LatencyRecorder, ClearResetsCountsAndKeepsCapacity) {
  hft::LatencyRecorder recorder(2);
  recorder.record(1);
  recorder.record(2);
  recorder.record(3);
  recorder.clear();
  EXPECT_EQ(recorder.count(), 0u);
  EXPECT_EQ(recorder.dropped(), 0u);
  EXPECT_EQ(recorder.capacity(), 2u);
}

TEST(LatencyRecorder, RejectsZeroCapacity) {
  EXPECT_THROW(hft::LatencyRecorder(0), std::invalid_argument);
}
} // namespace
