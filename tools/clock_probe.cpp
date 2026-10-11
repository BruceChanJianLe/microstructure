// clock_probe: what can this machine's clocks actually measure?
//
// Prints, for steady_clock and the CPU cycle counter: the cost of one read,
// the smallest step you can observe, and (for the counter) its rate.
// Then it re-times workload with the stack's harness (later).
// Build and run:
//   cmake --workflow --preset release && ./build/release/tools/clock_probe

#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

#include "hft/common/clock.hpp"
#include "hft/common/latency.hpp"
#include "hft/common/measure.hpp"

namespace {

constexpr std::size_t kReads = 200'000;

// Back-to-back reads tell you one of two things. If some deltas are zero,
// the clock advances more slowly than you can read it: the smallest non-zero
// step is its real granularity. If no delta is zero, every read alreadys sees
// a new value: the smallest step is just the cost of one read, and the clock's
// true resolution is finer thatn that.
const char *step_meaning(std::int64_t min_delta) {
  return min_delta == 0
             ? "clock granularity (reads are faster than the clock moves)"
             : "read cost (every read sees a new value; resolution is finer)";
}

void print_summary(const char *label, const hft::LatencySummary &s,
                   const char *unit) {
  std::printf(
      "  %-28s min %6lld  p50 %6lld  p99 %6lld  p99.9 %7lld  max %9lld %s\n",
      label, static_cast<long long>(s.min), static_cast<long long>(s.p50),
      static_cast<long long>(s.p99), static_cast<long long>(s.p999),
      static_cast<long long>(s.max), unit);
}

// Back-to-back reads: each delta is the cost of one read, and the smallest
// non-zero delta is the finest step the clock shows.
void probe_steady_clock() {
  hft::LatencyRecorder deltas(kReads);
  std::int64_t smallest_step = std::numeric_limits<std::int64_t>::max();
  std::int64_t prev = hft::steady_ns();
  for (std::size_t i = 0; i < kReads; ++i) {
    const std::int64_t curr = hft::steady_ns();
    const std::int64_t delta = curr - prev;
    deltas.record(delta);
    if (delta > 0 && delta < smallest_step)
      smallest_step = delta;
    prev = curr;
  }

  const auto s = deltas.summarize();
  std::printf("steady_clock (std::chrono::steady_clock)\n");
  print_summary("back-to-back read delta:", s, "ns");
  std::printf("  smallest non-zero step:      %lld ns = %s\n\n",
              static_cast<long long>(smallest_step), step_meaning(s.min));
}

void probe_cycle_counter() {
  std::printf("cycle counter (%s)\n",
#if defined(__x86_64__)
              "x86-64 RDTSC"
#elif defined(__aarch64__)
              "AArch64 CNTVCT_EL0"
#else
              "none"
#endif
  );

  if (!hft::kHasCycleCounter) {
    std::printf("  not available on this architecture\n\n");
    return;
  }

  const auto clock = hft::CycleClock::calibrate(std::chrono::milliseconds(200));
  const std::uint64_t reported = hft::reported_cycle_hz();
  std::printf("  calibrated rate:             %.3f MHz (one tick = %.3f ns)\n",
              clock.hz() / 1e6, clock.ns_per_tick());

  if (reported != 0) {
    const double ppm = (clock.hz() - static_cast<double>(reported)) /
                       static_cast<double>(reported) * 1e6;
    std::printf("  hardware-reported rate:      %.3f MHz (calibration off by "
                "%.0f ppm)\n",
                static_cast<double>(reported) / 1e6, ppm);
  } else {
    std::printf("  hardware-reported rate:      not exposed; calibration is "
                "the only source\n");
  }

  hft::LatencyRecorder ticks(kReads);
  std::uint64_t smallest_step = std::numeric_limits<std::uint64_t>::max();
  std::uint64_t prev = hft::cycles();
  for (std::size_t i = 0; i < kReads; ++i) {
    const std::uint64_t curr = hft::cycles();
    const std::uint64_t delta = curr - prev;
    ticks.record(static_cast<std::int64_t>(delta));
    if (delta > 0 && delta < smallest_step)
      smallest_step = delta;
    prev = curr;
  }

  const auto s = ticks.summarize();
  print_summary("back-to-back read delta:", s, "ticks");
  std::printf("  smallest non-zero step:      %llu ticks = %.1f ns = %s\n\n",
              static_cast<unsigned long long>(smallest_step),
              clock.to_ns(smallest_step), step_meaning(s.min));
}

// Sim workload (sum of 0..999,999), measured the way the stack measures.
std::uint64_t sim_workload() {
  std::uint64_t value = 0;
  for (std::uint64_t i = 0; i < 1'000'000; ++i) {
    value += i;
    hft::do_not_optimize(
        value); // keep every iteration, without a volatile store
  }
  return value;
}

void retime_sim() {
  const auto s = hft::time_calls(sim_workload, {.samples = 200, .warmup = 20});
  std::printf("Lab 6 workload, 200 samples after 20 warm-up calls\n");
  print_summary("per call:", s, "ns");
#if defined(NDEBUG)
  std::printf("  (optimized build)\n");
#else
  std::printf("  (debug build: numbers are not representative; use the release "
              "preset)\n");
#endif
}

} // namespace

int main() {
  probe_steady_clock();
  probe_cycle_counter();
  retime_sim();
  return 0;
}
