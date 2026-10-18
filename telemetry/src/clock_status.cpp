#include "hft/telemetry/clock_status.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/timex.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "hft/common/clock.hpp"

extern char **environ;

namespace hft::telemetry {

namespace {

constexpr int kStaUnsync = 0x0040; // <sys/timex.h>, the same on every Linux
constexpr int kStaNano = 0x2000;

std::vector<std::string_view> split(std::string_view line, char by) {
  std::vector<std::string_view> out;
  for (;;) {
    const std::size_t at = line.find(by);
    out.push_back(line.substr(0, at));
    if (at == std::string_view::npos)
      return out;
    line.remove_prefix(at + 1);
  }
}

bool number(std::string_view text, double &out) {
  if (text.empty() || text.size() > 63)
    return false;
  char buffer[64];
  text.copy(buffer, text.size());
  buffer[text.size()] = '\0';
  char *end = nullptr;
  out = std::strtod(buffer, &end);
  return end == buffer + text.size() && std::isfinite(out);
}

} // namespace

KernelClock kernel_clock_from(int state, int status, long offset, long freq,
                              long max_error_us, long est_error_us,
                              int tai) noexcept {
  KernelClock k;
  k.state = state;
  k.synchronized = (status & kStaUnsync) == 0;
  k.offset_ns = (status & kStaNano) != 0 ? offset : offset * 1000;
  k.frequency_ppm = static_cast<double>(freq) / 65536.0;
  k.max_error_ns = max_error_us * 1000;
  k.est_error_ns = est_error_us * 1000;
  k.tai_offset_s = tai;
  return k;
}

std::optional<KernelClock> read_kernel_clock() noexcept {
#if defined(__linux__)
  struct timex tx{};
  tx.modes = 0; // read only: no privilege needed
  const int state = ::adjtimex(&tx);
  if (state < 0)
    return std::nullopt;
  return kernel_clock_from(state, tx.status, tx.offset, tx.freq, tx.maxerror,
                           tx.esterror, tx.tai);
#else
  return std::nullopt;
#endif
}

double ChronyTracking::bound_s() const noexcept {
  return std::fabs(system_offset_s) + root_dispersion_s + 0.5 * root_delay_s;
}

std::optional<ChronyTracking> parse_chrony_tracking(std::string_view line) {
  while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
    line.remove_suffix(1);
  const auto f = split(line, ',');
  if (f.size() != 14)
    return std::nullopt;
  ChronyTracking t;
  t.reference_id = std::string(f[0]);
  t.reference = std::string(f[1]);
  double stratum = 0;
  double *numbers[] = {&t.reference_time_s,  &t.system_offset_s,
                       &t.last_offset_s,     &t.rms_offset_s,
                       &t.frequency_ppm,     &t.residual_frequency_ppm,
                       &t.skew_ppm,          &t.root_delay_s,
                       &t.root_dispersion_s, &t.update_interval_s};
  if (!number(f[2], stratum) || stratum < 0 || stratum > 16)
    return std::nullopt;
  t.stratum = static_cast<int>(stratum);
  for (std::size_t i = 0; i < 10; ++i) {
    if (!number(f[3 + i], *numbers[i]))
      return std::nullopt;
  }
  t.leap_status = std::string(f[13]);
  return t;
}

std::optional<ChronyTracking> read_chrony_tracking() {
  int out[2];
  if (::pipe(out) != 0)
    return std::nullopt;
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null",
                                   O_WRONLY, 0);
  posix_spawn_file_actions_addclose(&actions, out[0]);
  posix_spawn_file_actions_addclose(&actions, out[1]);
  char arg0[] = "chronyc", arg1[] = "-n", arg2[] = "-c", arg3[] = "tracking";
  char *argv[] = {arg0, arg1, arg2, arg3, nullptr};
  pid_t child = 0;
  const int spawned =
      ::posix_spawnp(&child, "chronyc", &actions, nullptr, argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  ::close(out[1]);
  if (spawned != 0) {
    ::close(out[0]);
    return std::nullopt;
  }
  std::string text;
  const std::int64_t deadline =
      steady_ns() +
      2'000'000'000; // chronyc gives up on its own after about a second
  for (;;) {
    const std::int64_t left = (deadline - steady_ns()) / 1'000'000;
    if (left <= 0)
      break;
    pollfd p{out[0], POLLIN, 0};
    if (::poll(&p, 1, static_cast<int>(left)) <= 0)
      break;
    char buffer[512];
    const ssize_t n = ::read(out[0], buffer, sizeof buffer);
    if (n <= 0)
      break;
    text.append(buffer, static_cast<std::size_t>(n));
    if (text.size() > 4096)
      break;
  }
  ::close(out[0]);
  ::kill(child, SIGKILL); // harmless if it has exited; ends it if it hangs
  int status = 0;
  ::waitpid(child, &status, 0);
  const std::size_t end = text.find('\n');
  return parse_chrony_tracking(std::string_view(text).substr(0, end));
}

ClockPair read_clock_pair() noexcept {
  ClockPair best{};
  std::int64_t best_gap = INT64_MAX;
  for (int attempt = 0; attempt < 100; ++attempt) {
    const std::int64_t before = steady_ns();
    const std::int64_t real = realtime_ns();
    const std::int64_t after = steady_ns();
    if (after - before < best_gap) {
      best_gap = after - before;
      best = {before + (after - before) / 2, real};
    }
    if (best_gap < 1'000)
      break;
  }
  return best;
}

bool ClockStepGuard::observe(ClockPair now) noexcept {
  if (!started_) {
    started_ = true;
    last_ = now;
    return false;
  }
  const std::int64_t steady = now.steady_ns - last_.steady_ns;
  const std::int64_t drift = (now.realtime_ns - last_.realtime_ns) - steady;
  const std::int64_t allowed =
      tolerance_ns_ + std::abs(steady) / 1'000'000 * slew_ppm_;
  last_ = now;
  if (std::abs(drift) <= allowed)
    return false;
  ++steps_;
  last_step_ns_ = drift;
  largest_step_ns_ = std::max(largest_step_ns_, std::abs(drift));
  return true;
}

} // namespace hft::telemetry
