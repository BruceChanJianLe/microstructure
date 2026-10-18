#pragma once

// Every stamp the stack takes is on one clock: steady (CLOCK_MONOTONIC), the
// cycle counter, realtime (CLOCK_REALTIME, which the kernel's software
// recieve stamps are on too), or a NIC's PTP hardware clock. A difference of
// two stamps on one clock of one machine needs no synchronization: it is good
// to the clock's resolution and the cost of reading it. Anything compared
// with UTC, or with another machine's clock, is only as good as the time
// service's bound, and this file reads that bound without privilege:
//
//  KernelClock     adjtimex(2) [syscall] with mode = 0: whether a time service
//                  is steering the clock, and the errors it reports. chrony
//                  keeps max_error up to date; the kernel adds 500us to it
//                  every second until the next update.
//
//  ChronyTracking  `chronyc -c tracking`: chrony's own bound,
//                  |offset| + root dispersion + root delay / 2. Over the
//                  internet, the root delay dominates: about 82ms on the
//                  machine.
//
//  ClockStepGuard  whether CLOCK_REALTIME was stepped (set, no slewed)
//                  between two looks: every realtime hop measure across a
//                  step is wrong by the step

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace hft::telemetry {

struct KernelClock {
  // adjtimex's return: TIME_OK 0, TIME_INS 1, TIME_DEL 2, TIME_OOP 3, TIME_WAIT
  // 4, TIME_ERROR 5
  int state = 0;
  // STA_UNSYNC clear: a time service is steering the clock
  bool synchronized = false;
  // the last offset the time service handed the kernel
  std::int64_t offset_ns = 0;
  // the kernel's frequency correction, positive when it speeds the clock up
  double frequency_ppm = 0.0;
  // the time service's bound on the clock's error, grown since its last update
  std::int64_t max_error_ns = 0;
  // its estimate of the error
  std::int64_t est_error_ns = 0;
  // TAI - UTC: 37 seconds since 2017
  int tai_offset_s = 0;
};

// The raw adjtimex fields, as struct timex holds them, made into a
// KernelClock: offset in microseconds, or nanoseconds wiht STA_NANO;
// frequency in ppm << 16; errors in microseconds
[[nodiscard]] KernelClock kernel_clock_from(int state, int status, long offset,
                                            long freq, long max_error_us,
                                            long est_error_us,
                                            int tai) noexcept;

// Reads the running kernel's (only Linux; nullopt otherwise or adjtimex fails)
[[nodiscard]] std::optional<KernelClock> read_kernel_clock() noexcept;

struct ChronyTracking {
  // hex, as chronyc prints it
  std::string reference_id;
  // the source's name or address
  std::string reference;
  int stratum = 0;
  // Unix time of the last update
  double reference_time_s = 0.0;
  // how far the system clock is from chrony's estimate of true time
  double system_offset_s = 0.0;
  double last_offset_s = 0.0;
  double rms_offset_s = 0.0;
  // the clock's own error, negative when slow
  double frequency_ppm = 0.0;
  double residual_frequency_ppm = 0.0;
  double skew_ppm = 0.0;
  // round trip to the stratum-1 source, summed over the chain
  double root_delay_s = 0.0;
  double root_dispersion_s = 0.0;
  double update_interval_s = 0.0;
  // Normal, Insert second, Delete second, Not synchronised
  std::string leap_status;

  // chronyc(1)'s bound on the system clock's error. [terminal]
  [[nodiscard]] double bound_s() const noexcept;
  [[nodiscard]] bool synchronized() const noexcept {
    return leap_status != "Not synchronised" && stratum > 0;
  }
};

// One line of `chronyc -c tracking` output: 14 comma-separated fields.
// nullopt if it is not one.
[[nodiscard]] std::optional<ChronyTracking>
parse_chrony_tracking(std::string_view line);

// Runs `chronyc -c tracking` (no privilege needed) and parses it; nullopt
// when chrony is not there or not answering. It takes milliseconds: call it
// off the hot path, once a second at most!
[[nodiscard]] std::optional<ChronyTracking> read_chrony_tracking();

// A realtime and a steady reading taken together: steady, realtime, steady,
// retried until the two steady reads are less than 1 microsecond apart, so
// the pair is not split by a preemption
struct ClockPair {
  std::int64_t steady_ns = 0;
  std::int64_t realtime_ns = 0;
};

[[nodiscard]] ClockPair read_clock_pair() noexcept;

// Counts steps of CLOCK_REALTIME: between two pairs, realtime moved against
// steady by more than a slew explains. On Linux CLOCK_MONOTONIC is slewed
// with CLOCK_REALTIME, so the two move apart only when realtime is set;
// elsewhere steady may run free, and a time service slews realtime by up to
// 500 ppm against it. (500 ppm = 500 microseconds)
class ClockStepGuard {
public:
#if defined(__linux__)
  static constexpr std::int64_t kDefaultSlewPpm = 0;
#else
  static constexpr std::int64_t kDefaultSlewPpm = 500;
#endif

  explicit ClockStepGuard(std::int64_t tolerance_ns = 2'000,
                          std::int64_t slew_ppm = kDefaultSlewPpm) noexcept
      : tolerance_ns_(tolerance_ns), slew_ppm_(slew_ppm) {}

  // True when this pair shows a step since the previous one
  bool observe(ClockPair now) noexcept;
  [[nodiscard]] std::uint64_t steps() const noexcept { return steps_; }
  // signed forward is positive
  [[nodiscard]] std::int64_t last_step_ns() const noexcept {
    return last_step_ns_;
  }
  // in size
  [[nodiscard]] std::int64_t largest_step_ns() const noexcept {
    return largest_step_ns_;
  }

private:
  std::int64_t tolerance_ns_, slew_ppm_;
  bool started_ = false;
  ClockPair last_{};
  std::uint64_t steps_ = 0;
  std::int64_t last_step_ns_ = 0, largest_step_ns_ = 0;
};

} // namespace hft::telemetry
