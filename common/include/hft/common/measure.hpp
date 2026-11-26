#pragma once

// A small timing harness: warm up, time each call, keep every sample.
//
// It fixes the three classic mistakes of a hand-rolled timer:
//   1. No warm-up: the first calls pay for cold caches, page faults and
//      branch predictors, so they are timed separately from steady state.
//   2. The optimizer deletes the work: results pass through
//      do_not_optimize(), so the compiler must assume they are used.
//   3. One number: every call is a sample and you get percentiles, because
//      in HFT the tail (p99, p99.9) matters more than the average.

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "hft/common/clock.hpp"
#include "hft/common/latency.hpp"

namespace hft {

// Tell the compiler `value` is read by something it cannot see, so the
// computation that produced it must happen.
template <class T> inline void do_not_optimize(T const &value) noexcept {
#if defined(__clang__)
  asm volatile("" : : "r,m"(value) : "memory");
#else
  asm volatile("" : : "m"(value) : "memory");
#endif
}

// Forces pending memory writes to be treated as observable
inline void clobber_memory() noexcept { asm volatile("" : : : "memory"); }

struct TimingOptions {
  std::size_t samples = 10'000; // timed calls kept as samples
  std::size_t warmup = 1'000;   // untimed calls made first
};

// Calls fn() warmup + samples times and return the pre-call latency in
// nanoseconds, measured with steady_clock. The clock read may costs tens of ns
// so for operations that short, time a batch inside fn and divide
template <class Fn>
[[nodiscard]] LatencySummary time_calls(Fn &&fn, TimingOptions options = {}) {
  LatencyRecorder recorder(options.samples);

  for (std::size_t i = 0; i < options.warmup; ++i) {
    if constexpr (std::is_void_v<std::invoke_result_t<Fn &>>) {
      fn();
    } else {
      do_not_optimize(fn());
    }
  }

  for (std::size_t i = 0; i < options.samples; ++i) {
    const std::int64_t start = steady_ns();
    if constexpr (std::is_void_v<std::invoke_result_t<Fn &>>) {
      fn();
    } else {
      do_not_optimize(fn());
    }
    clobber_memory();
    recorder.record(steady_ns() - start);
  }

  return recorder.summarize();
}

} // namespace hft
