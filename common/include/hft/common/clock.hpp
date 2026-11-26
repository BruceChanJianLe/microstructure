#pragma once
// Time sources for latency measurement.
//
//   steady_ns()  std::chrono::steady_clock in nanoseconds. Portable and
//                monotonic. On Linux it is clock_gettime(CLOCK_MONOTONIC)
//                through the vDSO, so no syscall, but still tens of ns.
//   cycles()     The CPU's free-running counter: RDTSC (Read Time-Stamp
//   Counter)
//                on x86-64, the CNTVCT_EL0 virtual counter on AArch64.
//                A single instruction. It counts ticks, not nanoseconds;
//                convert with a CycleClock calibrated against steady_clock.
//
// Use cycles() + CycleClock on the hot path (store raw ticks, convert later)
// and steady_ns() wherever portability matters more than the last few ns.

#include <chrono>
#include <cstdint>

#if defined(__x86_64__)
#include <x86intrin.h>
#endif

namespace hft {

#if defined(__x86_64__) || defined(__aarch64__)
inline constexpr bool kHasCycleCounter = true;
#else
inline constexpr bool kHasCycleCounter = false;
#endif

[[nodiscard]] inline std::int64_t steady_ns() noexcept {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Wall-clock time in nanoseconds since the Unix epoch (CLOCK_REALTIME). It can
// jump when NTP or PTP corrects it, so only use it to compare with stamps on
// the same clock, such as the kernel's packet receive timestamps.
[[nodiscard]] inline std::int64_t realtime_ns() noexcept {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// Reads the raw counter, or returns 0 where there is none (kHasCycleCounter).
// The read is not serializing: the CPU may move it a few cycles relative to
// neighbouring instructions, which only matters for spans of a few ns.
[[nodiscard]] inline std::uint64_t cycles() noexcept {
#if defined(__x86_64__)
  return __rdtsc();
#elif defined(__aarch64__)
  std::uint64_t ticks;
  asm volatile("mrs %0, cntvct_el0" : "=r"(ticks));
  return ticks;
#else
  return 0;
#endif
}

// Counter rate the hardware reports, in Hz. AArch64 publishes it in
// CNTFRQ_EL0; x86-64 has no architectural register for the TSC rate, so this
// returns 0 there and you must calibrate.
[[nodiscard]] std::uint64_t reported_cycle_hz() noexcept;

// Converts counter ticks to nanoseconds.
class CycleClock {
public:
  // Measures the counter rate against steady_clock by spinning for `window`.
  // Longer windows give a more precise rate. Throws std::runtime_error when
  // the platform has no counter or the measurement is unusable.
  [[nodiscard]] static CycleClock
  calibrate(std::chrono::nanoseconds window = std::chrono::milliseconds(50));

  // Builds a clock from a known rate in Hz (e.g. reported_cycle_hz()).
  // Throws std::invalid_argument when hz is not positive.
  [[nodiscard]] static CycleClock from_hz(double hz);

  [[nodiscard]] double hz() const noexcept { return ticks_per_ns_ * 1e9; }
  [[nodiscard]] double ticks_per_ns() const noexcept { return ticks_per_ns_; }

  // Length of one tick in nanoseconds. This is the counter's unit, not
  // necessarily the smallest step you can observe: some counters advance in
  // jumps of many ticks (measure that with tools/clock_probe).
  [[nodiscard]] double ns_per_tick() const noexcept {
    return 1.0 / ticks_per_ns_;
  }

  [[nodiscard]] double to_ns(std::uint64_t ticks) const noexcept {
    return static_cast<double>(ticks) / ticks_per_ns_;
  }

private:
  explicit CycleClock(double ticks_per_ns) noexcept
      : ticks_per_ns_(ticks_per_ns) {}
  double ticks_per_ns_;
};

} // namespace hft
