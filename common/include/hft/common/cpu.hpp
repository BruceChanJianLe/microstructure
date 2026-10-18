#pragma once

// Putting hot threads where they belong: CPU pinning and real-time scheduling.
//
// Linux only. On other systems the calls report OsStatus::unsupported, so the
// rest of the stack still builds and its tests still run there.
//
// Nothing here aborts when the OS says no. Without privileges, SCHED_FIFO is
// refused (EPERM) and the thread keeps running with normal scheduling; the
// caller gets that answer in an OsResult and decides what to do with it.

#include <cstdint>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace hft {

enum class OsStatus {
  ok,
  unsupported,
  permission_denied,
  invalid_argument,
  failed
};

struct OsResult {
  OsStatus status = OsStatus::ok;
  int error = 0;      // errno when the OS refuesed, otherwise 0
  std::string detail; // what went wrong and what to do about it; empty when ok

  [[nodiscard]] bool ok() const noexcept { return status == OsStatus::ok; }
};

/**
 *  \brief Parses a Linux CPU list such as "0-7,16,18-19"
 *         (sysfs and cpuset format)
 *
 *  \attention Throws std::invalid_argument on malformed input
 **/
[[nodiscard]] std::vector<int> parse_cpu_list(std::string_view text);

/**
 *  \brief The inverse: formats CPUs as a compact list such as "0-7,16"
 **/
[[nodiscard]] std::string format_cpu_list(const std::vector<int> &cpus);

/**
 *  \brief Parses a Linux CPU mask such as "ffff03" or "00000000,00ffffff" (hex,
 *         most significant first, in 32-bit groups), the form some files have
 *         no list for (/proc/irq/default_smp_affinity).
 *
 *  \attention Throws std::invalid_argument on anything but hex digits and
 *             commas
 **/
[[nodiscard]] std::vector<int> parse_cpu_mask(std::string_view text);

/**
 *  \brief CPUs this process may run on (its affinity mask), ascending
 *
 *  \return Empty when the platform cannot tell
 */
[[nodiscard]] std::vector<int> allowed_cpus();

/**
 *  \brief The performance cores of an Intel hybrid CPU
 *         (/sys/devices/cpu_core/cpus)
 *
 *  \return Empty when the CPU is not hybrid or the platform cannot tell.
 */
[[nodiscard]] std::vector<int> performance_cpus();

/**
 *  \brief CPUs isolated from the scheduler at boo (isolcpus=), ascending
 */
[[nodiscard]] std::vector<int> isolated_cpus();

/**
 * \brief CPUs whose scheduler tick stops while one task runs (nohz_full=), as
 * the kernel applied it, ascending.
 */
[[nodiscard]] std::vector<int> nohz_full_cpus();

struct IsolationRequest {
  // isolcpus=[flags,] list
  std::vector<int> isolcpus;
  // its flags (domain, managed_irq, nohz)
  std::vector<std::string> isolcpus_flags;
  // nohz_full=list
  std::vector<int> nohz_full;
};

/**
 * \brief The value of a kernel command line's last "name=value" word, the one
 *        the kernel goes by, upparsed (rcu_nocbs=, irqaffinity=)
 *
 * \return Empty when there is none
 */
[[nodiscard]] std::string_view kernel_parameter(std::string_view cmdline,
                                                std::string_view name);

[[nodiscard]] IsolationRequest
parse_isolation_request(std::string_view cmdline);
// From /proc/cmdline; empty off Linux
[[nodiscard]] IsolationRequest isolation_request();

/**
 * \brief Where each interrupt is delivered now
 *        (/proc/irq/N/effective_affinity_list), and the names of its handlers.
 *        Readable without privilege.
 */
struct IrqPlacement {
  int irq = 0;
  std::string name;
  std::vector<int> cpus;
};

[[nodiscard]] std::vector<IrqPlacement> irq_placements();

// The CPU the calling thread is running on right now, or -1 if unknown
[[nodiscard]] int current_cpu() noexcept;

// One idle turn of a busy-polling loop: tells the CPU that this is a spin, so
// it waits a few tens of ns and draws less power instead of re-reading, as
// fast as it can, a cache line another core is about to write. PAUSE on
// x86-64; ISB on AArch64, where YIELD is a no-op on most cores.
// The engine's idle loop took 213 ns off the venue's p50 with it
inline void spin_pause() noexcept {
#if defined(__x86_64__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  asm volatile("isb" ::: "memory");
#endif
}

/**
 * \brief Restricts the calling thread to one CPU
 */
OsResult pin_current_thread(int cpu);

enum class SchedPolicy { other, fifo, round_robin, batch, idle, unknown };

struct ThreadSched {
  SchedPolicy policy = SchedPolicy::unknown;
  int priority = 0; // 1-99 for fifo/round_robin, 0 otherwise
};

/**
 * \brief The calling thread's scheduling policy and real-time priority
 */
[[nodiscard]] ThreadSched current_thread_sched();

/**
 * \brief The highest real-time priority this process may request without
 *        CAP_SYS_NICE (RLIMIT_RTPRIO). 0 means real-time needs privileges.
 */
[[nodiscard]] int rtprio_limit();

/**
 * \brief Switches the calling thread to SCHED_FIFO at `priority` (1-99)
 */
OsResult make_current_thread_realtime(int priority);

/**
 * \brief What took the CPU away from the calling thread so far:
 *        page faults, and context switches it did not ask for (a thread that
 *        never blocks should see none). Read it before and after the hot loop
 *        and subtract (using since method)
 */
struct ThreadInterruptions {
  // A page mapped in without disk I/O
  long minor_faults = 0;
  // A page read from disk
  long major_faults = 0;
  // Preempted: something else ran on its CPU
  long involuntary_switches = 0;
  // It blocked or yielded
  long voluntary_switches = 0;

  [[nodiscard]] ThreadInterruptions
  since(const ThreadInterruptions &before) const noexcept {
    return {minor_faults - before.minor_faults,
            major_faults - before.major_faults,
            involuntary_switches - before.involuntary_switches,
            voluntary_switches - before.voluntary_switches};
  }
};

/**
 * \brief The calling thread's counters (getrusage RUSAGE_THREAD)
 *
 * \return None where the platform does not count per thread
 */
[[nodiscard]] std::optional<ThreadInterruptions>
thread_interruptions() noexcept;

/**
 * \brief The calling thread's id as kernel knows it (gettid)
 *
 * \return 0 where there is none, otherwise the proces id in /proc
 */
[[nodiscard]] std::int64_t current_thread_id() noexcept;

/**
 * \brief Another thread's counters, read from /proc/<pid>/task/<tid>/stat and
 *        status, as its user may be without privilege, so a separate process
 *        can watch a hot thread without the thread doing anything.
 *
 * \return None off Linux, or once the thread has gone
 */
std::optional<ThreadInterruptions> thread_interruptions(std::int64_t pid,
                                                        std::int64_t tid);

struct ThreadPlacement {
  // Pin to this CPU
  std::optional<int> cpu;
  // Then request SCHED_FIFO at this priority
  std::optional<int> fifo_priority;
};

struct PlacedThread {
  std::jthread thread;
  // ok when no pinning was requested
  OsResult pinned;
  // ok when no real-time priority was requested
  OsResult realtime;
};

/**
 * \brief Starts `body` on a new thread that first applies `placement` to itself
 *        pinning and priority belong to the hot thread, not to main().
 *
 * \attention Returns after the placement was attempted, so the results are
 *            known before `body` runs.
 *            A refused placement does not stop the thread, check the results.
 */
[[nodiscard]] PlacedThread
start_placed_thread(ThreadPlacement placement,
                    std::function<void(std::stop_token)> body);
} // namespace hft
