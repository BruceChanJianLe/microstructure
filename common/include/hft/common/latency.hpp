#pragma once

// Latency samples and their percentiles.
//
// LatencyRecorder reserves and touches all of its memory up front, so
// record() never allocates or page-faults while you are measuring: either
// would show up in the numbers. Samples beyond capacity are counted
// as dropped instead of silently growing the buffer.
//
// Percentiles use the nearest-rank method on the exact samples.
// **NOTE** plan to switch to an HdrHistogram-style recorder when sample
// counts get too large to keep.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace hft {
struct LatencySummary {
  std::size_t count = 0;
  std::size_t dropped = 0;
  std::int64_t min = 0;
  std::int64_t p50 = 0;
  std::int64_t p90 = 0;
  std::int64_t p99 = 0;
  std::int64_t p999 = 0;
  std::int64_t max = 0;
  double mean = 0.0;
};

// Nearest-rank percentile of already sorted samples: the smallest value with
// at least p% of the samples at or below it. p is in [0, 100]; p = 0 gives
// the minimum. Throws std::invalid_argument on empty input or p out of range.
[[nodiscard]] std::int64_t percentile(std::span<const std::int64_t> sorted,
                                      double p);

class LatencyRecorder {
public:
  explicit LatencyRecorder(std::size_t capacity);

  void record(std::int64_t value) noexcept {
    if (samples_.size() < samples_.capacity()) {
      // Never reallocates: size < capacity
      samples_.push_back(value);
    } else {
      ++dropped_;
    }
  }

  [[nodiscard]] std::size_t count() const noexcept { return samples_.size(); }
  [[nodiscard]] std::size_t dropped() const noexcept { return dropped_; }
  [[nodiscard]] std::size_t capacity() const noexcept {
    return samples_.capacity();
  }
  [[nodiscard]] std::span<const std::int64_t> samples() const noexcept {
    return samples_;
  }

  void clear() noexcept {
    samples_.clear();
    dropped_ = 0;
  }

  // Sorts a copy of the samples, so call it after measuring, not during.
  // An empty recorder gives an all-zero summary.
  [[nodiscard]] LatencySummary summarize() const;

private:
  std::vector<std::int64_t> samples_;
  std::size_t dropped_ = 0;
};

} // namespace hft
