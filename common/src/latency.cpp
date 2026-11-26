#include "hft/common/latency.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <stdexcept>
#include <vector>

namespace hft {
std::int64_t percentile(std::span<const std::int64_t> sorted, double p) {
  if (sorted.empty()) {
    throw std::invalid_argument("percentile of an empty sample set");
  }

  if (!(p >= 0.0 && p <= 100.0)) {
    throw std::invalid_argument("percentile must be within [0, 100]");
  }

  const std::size_t n = sorted.size();
  // rank = ceil(p/100 * n), 1-based, The small epsilon keeps values such as
  // 99.9% of 1000 at rank 999 despite 99.9 having no exact binary form.
  const double exact = p / 100.0 * static_cast<double>(n);
  const auto rank = static_cast<std::size_t>(std::ceil(exact - 1e-9));

  return sorted[std::clamp<std::size_t>(rank, 1, n) - 1];
}

LatencyRecorder::LatencyRecorder(std::size_t capacity) {
  if (capacity == 0) {
    throw std::invalid_argument("LatencyRecorder capacity must be positive");
  }
  // Size up then back down: to ensure no page fault while measuring, typically
  // OS may still (depending on which OS) result in page fault then allocate.
  samples_.resize(capacity);
  samples_.clear();
}

LatencySummary LatencyRecorder::summarize() const {
  LatencySummary out;
  out.count = samples_.size();
  out.dropped = dropped_;
  if (samples_.empty()) {
    return out;
  }

  std::vector<std::int64_t> sorted(samples_);
  std::sort(sorted.begin(), sorted.end());
  out.min = sorted.front();
  out.max = sorted.back();
  out.p50 = percentile(sorted, 50.0);
  out.p90 = percentile(sorted, 90.0);
  out.p99 = percentile(sorted, 99.0);
  out.p999 = percentile(sorted, 99.9);

  const long double total = std::accumulate(
      sorted.begin(), sorted.end(), 0.0L, [](long double acc, std::int64_t v) {
        return acc + static_cast<long double>(v);
      });
  out.mean =
      static_cast<double>(total / static_cast<long double>(sorted.size()));

  return out;
}

} // namespace hft
