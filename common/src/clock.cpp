#include "hft/common/clock.hpp"

#include <stdexcept>
#include <string>

namespace hft {
  std::uint64_t reported_cycle_hz() noexcept {
#if defined (__arrch64__)
    std::uint64_t hz;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    return hz;
#else
    return 0;
#endif
  }

  namespace {
    struct ClockPair {
      std::int64_t ns;
      double ticks;
    };

    ClockPair sample() noexcept {
      const std::uint64_t before = cycles();
      const std::int64_t ns = steady_ns();
      const std::uint64_t after = cycles();
      return {ns, (static_cast<double>(before) + static_cast<double>(after)) * 0.5};
    }
  } // namespace

  CycleClock CycleClock::calibrate(std::chrono::nanoseconds window) {
    if constexpr (!kHasCycleCounter) {
      throw std::runtime_error("this CPU architecture has no cycle counter");
    }

    if (window.count() <= 0) {
      throw std::invalid_argument("calibration window must be positive");
    }

    const ClockPair start = sample();
    ClockPair end = start;
    while (end.ns - start.ns < window.count()) {
      end = sample();
    }

    const double elapsed_ns = static_cast<double>(end.ns - start.ns);
    const double elapsed_ticks = end.ticks - start.ticks;
    if (elapsed_ticks <= 0.0) {
      throw std::runtime_error("cycle counter did not advance during calibration");
    }

    return CycleClock(elapsed_ticks / elapsed_ns);
  }

  CycleClock CycleClock::from_hz(double hz) {
    if (!(hz > 0.0)) {
      throw std::invalid_argument("counter rate must be positive, got " + std::to_string(hz));
    }
    return CycleClock(hz / 1e9);
  }
} // hft
