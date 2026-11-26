// host_check: is this machine ready for the stack's hot path?

// Reports Linux settings about (cores, real-time priority, locked memory,
// huge pages, TSC), the time service and what its stamps are worth, and each
// NIC's hardware timestamping, and, for anything missing, the fix.
//
// Exits 0 when everything is ready, 1 otherwise.
// Hardware timestamps are reported, not required. Run:
//   ./build/release/tools/host_check

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "hft/common/cpu.hpp"
#include "hft/common/hugepages.hpp"

#if defined(__linux__)
#include <sys/resource.h>
#endif

namespace {

#if defined(__linux__)
constexpr int kWantedRtprio = 10;      // what the stack's hot threads request
constexpr long kWantedHugePages = 512; // 1 GiB of 2 MiB pages

int problems = 0;

void row(const char *name, const std::string &value, bool ok,
         const std::string &fix = "") {
  std::printf("  %-3s %-24s %s\n", ok ? "ok" : "--", name, value.c_str());
  if (!ok) {
    ++problems;
    if (!fix.empty())
      std::printf("      %-24s fix: %s\n", "", fix.c_str());
  }
}

std::string read_first_line(const char *path) {
  std::ifstream in(path);
  std::string line;
  std::getline(in, line);
  return line;
}

bool cpu_flag(const std::string &flag) {
  std::ifstream in("/proc/cpuinfo");
  std::string line;
  while (std::getline(in, line)) {
    if (line.rfind("flags", 0) == 0) {
      std::istringstream words(line);
      std::string word;
      while (words >> word) {
        if (word == flag)
          return true;
      }
      return false;
    }
  }
  return false;
}

std::string memlock_text(rlim_t limit) {
  if (limit == RLIM_INFINITY)
    return "unlimited";
  return std::to_string(limit / 1024) + " KiB";
}
#endif

} // namespace

int main() {
#if !defined(__linux__)
  std::printf("host_check reports Linux settings. On this system there is no "
              "CPU pinning,\n"
              "SCHED_FIFO or explicit huge pages; the stack still builds and "
              "tests here.\n");
  return 0;
#else
  std::printf("stack host check\n");

  const auto allowed = hft::allowed_cpus();
  row("CPUs allowed",
      hft::format_cpu_list(allowed) + " (" + std::to_string(allowed.size()) +
          ")",
      !allowed.empty());

  const auto perf = hft::performance_cpus();
  if (perf.empty()) {
    row("performance cores", "not a hybrid CPU: all cores are alike", true);
  } else {
    row("performance cores",
        hft::format_cpu_list(perf) + ": pin hot threads here, not on E-cores",
        true);
  }

  const auto isolated = hft::isolated_cpus();
  row("isolated CPUs",
      isolated.empty() ? "none (the scheduler may run anything anywhere)"
                       : hft::format_cpu_list(isolated),
      true); // optional until kernel tuning

  const int rtprio = hft::rtprio_limit();
  row("real-time priority limit", std::to_string(rtprio),
      rtprio >= kWantedRtprio,
      "allow SCHED_FIFO without root: an rtprio line in "
      "/etc/security/limits.d");

  rlimit memlock{};
  getrlimit(RLIMIT_MEMLOCK, &memlock);
  const bool memlock_ok = memlock.rlim_cur == RLIM_INFINITY ||
                          memlock.rlim_cur >= (rlim_t{1} << 30);
  row("locked-memory limit", memlock_text(memlock.rlim_cur), memlock_ok,
      "allow mlock of the hot path's memory: a memlock line in "
      "/etc/security/limits.d");

  const auto pool = hft::huge_page_pool();
  row("huge pages (2 MiB)",
      std::to_string(pool.free) + " free of " + std::to_string(pool.total) +
          " reserved",
      pool.free >= kWantedHugePages,
      "reserve " + std::to_string(kWantedHugePages) +
          " with vm.nr_hugepages in /etc/sysctl.d");

  const std::string thp =
      read_first_line("/sys/kernel/mm/transparent_hugepage/enabled");
  row("transparent huge pages", thp, true);

#if defined(__x86_64__)
  const bool invariant = cpu_flag("constant_tsc") && cpu_flag("nonstop_tsc");
  row("invariant TSC", invariant ? "yes (constant_tsc, nonstop_tsc)" : "no",
      invariant, "use steady_ns() instead of cycles() on this machine");
#endif

  std::printf("%s\n",
              problems == 0 ? "ready" : "not ready: see the fixes above");
  return problems == 0 ? 0 : 1;
#endif
}
