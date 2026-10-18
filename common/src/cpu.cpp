#include "hft/common/cpu.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace hft {
namespace {
[[maybe_unused]] std::string read_text_file(const char *path) {
  std::ifstream in(path);
  std::ostringstream text;
  text << in.rdbuf();
  return in ? text.str() : std::string{};
}

[[maybe_unused]] OsResult unsupported(const char *what) {
  return {OsStatus::unsupported, 0, std::string(what) + " needs Linux"};
}

int parse_cpu_number(std::string_view s) {
  int value = 0;
  const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
  if (s.empty() || ec != std::errc{} || end != s.data() + s.size()) {
    throw std::invalid_argument("bad CPU list entry '" + std::string(s) + "'");
  }
  return value;
}
} // namespace

std::vector<int> parse_cpu_list(std::string_view text) {
  const auto blank = [](char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
  };
  while (!text.empty() && blank(text.front()))
    text.remove_prefix(1);
  while (!text.empty() && blank(text.back()))
    text.remove_suffix(1);

  std::vector<int> cpus;
  while (!text.empty()) {
    const std::size_t comma = text.find(',');
    const std::string_view part = text.substr(0, comma);
    text = comma == std::string_view::npos ? std::string_view{}
                                           : text.substr(comma + 1);
    if (comma != std::string_view::npos && text.empty()) {
      throw std::invalid_argument("CPU list ends with a comma");
    }
    const std::size_t dash = part.find('-');
    if (dash == std::string_view::npos) {
      cpus.push_back(parse_cpu_number(part));
      continue;
    }
    const int first = parse_cpu_number(part.substr(0, dash));
    const int last = parse_cpu_number(part.substr(dash + 1));
    if (first > last) {
      throw std::invalid_argument("CPU range '" + std::string(part) +
                                  "' runs backwards");
    }
    for (int cpu = first; cpu <= last; ++cpu)
      cpus.push_back(cpu);
  }
  std::sort(cpus.begin(), cpus.end());
  cpus.erase(std::unique(cpus.begin(), cpus.end()), cpus.end());
  return cpus;
}

std::string format_cpu_list(const std::vector<int> &cpus) {
  std::vector<int> sorted(cpus);
  std::sort(sorted.begin(), sorted.end());
  sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

  std::string out;
  for (std::size_t i = 0; i < sorted.size();) {
    std::size_t j = i;
    while (j + 1 < sorted.size() && sorted[j + 1] == sorted[j] + 1)
      ++j;
    if (!out.empty())
      out += ',';
    out += std::to_string(sorted[i]);
    if (j > i)
      out += '-' + std::to_string(sorted[j]);
    i = j + 1;
  }

  return out;
}

std::vector<int> parse_cpu_mask(std::string_view text) {
  const auto blank = [](char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
  };
  while (!text.empty() && blank(text.front()))
    text.remove_prefix(1);
  while (!text.empty() && blank(text.back()))
    text.remove_suffix(1);

  // The last digit holds CPUs 0-3; the commas between 32-bit groups only
  // help the eye.
  std::vector<int> cpus;
  int base = 0;
  for (auto it = text.rbegin(); it != text.rend(); ++it) {
    const char c = *it;
    if (c == ',')
      continue;
    int digit = 0;
    if (c >= '0' && c <= '9') {
      digit = c - '0';
    } else if (c >= 'a' && c <= 'f') {
      digit = c - 'a' + 10;
    } else if (c >= 'A' && c <= 'F') {
      digit = c - 'A' + 10;
    } else {
      throw std::invalid_argument("bad CPU mask '" + std::string(text) + "'");
    }
    for (int bit = 0; bit < 4; ++bit) {
      if ((digit >> bit) & 1)
        cpus.push_back(base + bit);
    }
    base += 4;
  }

  std::sort(cpus.begin(), cpus.end());
  return cpus;
}

std::vector<int> allowed_cpus() {
  std::vector<int> cpus;
#if defined(__linux__)
  cpu_set_t set;
  CPU_ZERO(&set);
  if (sched_getaffinity(0, sizeof(set), &set) == 0) {
    // glibc's CPU_* macros take a size_t index
    for (std::size_t cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
      if (CPU_ISSET(cpu, &set))
        cpus.push_back(static_cast<int>(cpu));
    }
  }
#endif
  return cpus;
}

std::vector<int> performance_cpus() {
#if defined(__linux__)
  return parse_cpu_list(read_text_file("/sys/devices/cpu_core/cpus"));
#else
  return {};
#endif
}

std::vector<int> isolated_cpus() {
#if defined(__linux__)
  return parse_cpu_list(read_text_file("/sys/devices/system/cpu/isolated"));
#else
  return {};
#endif
}

std::vector<int> nohz_full_cpus() {
#if defined(__linux__)
  const std::string text = read_text_file("/sys/devices/system/cpu/nohz_full");
  return text.rfind("(null)", 0) == 0
             ? std::vector<int>{}
             : parse_cpu_list(text); // older kernels print "(null)"
#else
  return {};
#endif
}

std::string_view kernel_parameter(std::string_view cmdline,
                                  std::string_view name) {
  std::string_view found;
  for (std::size_t at = 0; at < cmdline.size();) {
    const std::size_t end =
        std::min(cmdline.find_first_of(" \t\n", at), cmdline.size());
    const std::string_view word = cmdline.substr(at, end - at);
    if (word.size() > name.size() && word.substr(0, name.size()) == name &&
        word[name.size()] == '=') {
      found = word.substr(name.size() +
                          1); // the last one counts, as for the kernel
    }
    at = end + 1;
  }

  return found;
}

IsolationRequest parse_isolation_request(std::string_view cmdline) {
  IsolationRequest out;
  // isolcpus=domain,managed_irq,2-7: flags first, then the list.
  std::string list;
  std::string_view iso = kernel_parameter(cmdline, "isolcpus");
  while (!iso.empty()) {
    const std::size_t comma = iso.find(',');
    const std::string_view part = iso.substr(0, comma);
    if (!part.empty() && (part.front() < '0' || part.front() > '9')) {
      out.isolcpus_flags.emplace_back(part);
      iso = comma == std::string_view::npos ? std::string_view{}
                                            : iso.substr(comma + 1);
      continue;
    }
    list = std::string(iso);
    break;
  }
  out.isolcpus = parse_cpu_list(list);
  out.nohz_full = parse_cpu_list(kernel_parameter(cmdline, "nohz_full"));
  return out;
}

IsolationRequest isolation_request() {
#if defined(__linux__)
  return parse_isolation_request(read_text_file("/proc/cmdline"));
#else
  return {};
#endif
}

std::vector<IrqPlacement> irq_placements() {
  std::vector<IrqPlacement> out;
#if defined(__linux__)
  std::error_code ec;
  for (const auto &entry :
       std::filesystem::directory_iterator("/proc/irq", ec)) {
    const std::string name = entry.path().filename().string();
    if (name.empty() ||
        name.find_first_not_of("0123456789") != std::string::npos)
      continue;
    IrqPlacement p;
    p.irq = std::stoi(name);
    try {
      p.cpus = parse_cpu_list(
          read_text_file((entry.path() / "effective_affinity_list").c_str()));
    } catch (const std::invalid_argument &) {
      continue;
    }
    for (const auto &handler :
         std::filesystem::directory_iterator(entry.path(), ec)) {
      if (!handler.is_directory(ec))
        continue;
      if (!p.name.empty())
        p.name += ',';
      p.name += handler.path().filename().string();
    }
    out.push_back(std::move(p));
  }
  std::sort(out.begin(), out.end(),
            [](const IrqPlacement &a, const IrqPlacement &b) {
              return a.irq < b.irq;
            });
#endif
  return out;
}

int current_cpu() noexcept {
#if defined(__linux__)
  return sched_getcpu();
#else
  return -1;
#endif
}

OsResult pin_current_thread(int cpu) {
#if defined(__linux__)
  if (cpu < 0 || cpu >= CPU_SETSIZE) {
    return {OsStatus::invalid_argument, EINVAL,
            "CPU " + std::to_string(cpu) + " is out of range"};
  }
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(static_cast<std::size_t>(cpu), &set);
  const int err = pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
  if (err == 0)
    return {};
  if (err == EINVAL) {
    return {OsStatus::invalid_argument, err,
            "CPU " + std::to_string(cpu) + " is not available to this process"};
  }
  return {OsStatus::failed, err,
          std::string("pthread_setaffinity_np: ") + std::strerror(err)};
#else
  (void)cpu;
  return unsupported("CPU pinning");
#endif
}

ThreadSched current_thread_sched() {
  ThreadSched out;
#if defined(__linux__)
  int policy = 0;
  sched_param param{};
  if (pthread_getschedparam(pthread_self(), &policy, &param) != 0)
    return out;
  out.priority = param.sched_priority;
  switch (policy) {
  case SCHED_OTHER:
    out.policy = SchedPolicy::other;
    break;
  case SCHED_FIFO:
    out.policy = SchedPolicy::fifo;
    break;
  case SCHED_RR:
    out.policy = SchedPolicy::round_robin;
    break;
  case SCHED_BATCH:
    out.policy = SchedPolicy::batch;
    break;
  case SCHED_IDLE:
    out.policy = SchedPolicy::idle;
    break;
  default:
    out.policy = SchedPolicy::unknown;
    break;
  }
#endif
  return out;
}

int rtprio_limit() {
#if defined(__linux__)
  rlimit limit{};
  if (getrlimit(RLIMIT_RTPRIO, &limit) != 0)
    return 0;
  if (limit.rlim_cur == RLIM_INFINITY || limit.rlim_cur > 99)
    return 99;
  return static_cast<int>(limit.rlim_cur);
#else
  return 0;
#endif
}

OsResult make_current_thread_realtime(int priority) {
#if defined(__linux__)
  if (priority < sched_get_priority_min(SCHED_FIFO) ||
      priority > sched_get_priority_max(SCHED_FIFO)) {
    return {OsStatus::invalid_argument, EINVAL,
            "SCHED_FIFO priority must be 1-99, got " +
                std::to_string(priority)};
  }
  sched_param param{};
  param.sched_priority = priority;
  const int err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
  if (err == 0)
    return {};
  if (err == EPERM) {
    return {OsStatus::permission_denied, err,
            "SCHED_FIFO priority " + std::to_string(priority) +
                " needs CAP_SYS_NICE or an RLIMIT_RTPRIO of at least that "
                "(current limit: " +
                std::to_string(rtprio_limit()) +
                "); see the limits.d entry"};
  }
  return {OsStatus::failed, err,
          std::string("pthread_setschedparam: ") + std::strerror(err)};
#else
  (void)priority;
  return unsupported("SCHED_FIFO");
#endif
}

std::optional<ThreadInterruptions> thread_interruptions() noexcept {
#if defined(__linux__)
  rusage u{};
  if (getrusage(RUSAGE_THREAD, &u) != 0)
    return std::nullopt;
  return ThreadInterruptions{u.ru_minflt, u.ru_majflt, u.ru_nivcsw, u.ru_nvcsw};
#else
  return std::nullopt;
#endif
}

std::int64_t current_thread_id() noexcept {
#if defined(__linux__)
  return static_cast<std::int64_t>(::gettid());
#else
  return 0;
#endif
}

std::optional<ThreadInterruptions> thread_interruptions(std::int64_t pid,
                                                        std::int64_t tid) {
#if defined(__linux__)
  const std::string dir =
      "/proc/" + std::to_string(pid) + "/task/" + std::to_string(tid) + "/";
  // stat: "tid (comm) state ppid ...": minflt is the 10th field, majflt the
  // 12th, counted from the start; comm may hold spaces and parentheses, so
  // count from the last ')'.
  const std::string stat = read_text_file((dir + "stat").c_str());
  const std::size_t close = stat.rfind(')');
  if (close == std::string::npos)
    return std::nullopt;
  std::istringstream fields(stat.substr(close + 2));
  std::string field;
  ThreadInterruptions t;
  for (int i = 3; fields >> field; ++i) { // field 3 is the state
    if (i == 10)
      t.minor_faults = std::stol(field);
    if (i == 12) {
      t.major_faults = std::stol(field);
      break;
    }
  }
  std::istringstream status(read_text_file((dir + "status").c_str()));
  bool switches = false;
  for (std::string line; std::getline(status, line);) {
    if (line.rfind("voluntary_ctxt_switches:", 0) == 0)
      t.voluntary_switches = std::stol(line.substr(24));
    if (line.rfind("nonvoluntary_ctxt_switches:", 0) == 0) {
      t.involuntary_switches = std::stol(line.substr(27));
      switches = true;
    }
  }
  if (!switches)
    return std::nullopt;
  return t;
#else
  (void)pid;
  (void)tid;
  return std::nullopt;
#endif
}

PlacedThread start_placed_thread(ThreadPlacement placement,
                                 std::function<void(std::stop_token)> body) {
  // The new thread owns the promise, so nothing it touches can be destroyed
  // by this function returning early.
  std::promise<std::pair<OsResult, OsResult>> placed;
  std::future<std::pair<OsResult, OsResult>> results = placed.get_future();

  PlacedThread out;
  out.thread =
      std::jthread([placement, body = std::move(body),
                    placed = std::move(placed)](std::stop_token stop) mutable {
        OsResult pinned;
        OsResult realtime;
        if (placement.cpu) {
          pinned = pin_current_thread(*placement.cpu);
        }
        if (placement.fifo_priority) {
          realtime = make_current_thread_realtime(*placement.fifo_priority);
        }
        placed.set_value({std::move(pinned), std::move(realtime)});
        if (body) {
          body(stop);
        }
      });
  auto [pinned, realtime] = results.get();
  out.pinned = std::move(pinned);
  out.realtime = std::move(realtime);
  return out;
}

// From /proc/cmdline; empty off Linux
// [[nodiscard]] IsolationRequest isolation_request();
} // namespace hft
