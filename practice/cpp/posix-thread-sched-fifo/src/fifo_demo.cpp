/**
 *  Two ways to start a SCHED_FIFO thread (both compiled every build)
 *
 *  Approach A: std::jthread, thread elevates itself after starting.
 *              Use when startup latency does NOT matter.
 *  Gain:       RAII join, stop_token, no extern "C", no raw handlers.
 *  Costs:      A window where thread runs at inherited policy and could
 *              potentially e preempted before reaching SCHED_FIFO.
 *
 *  ===========================================================================
 *
 *  Approach B: pthread_create with a pthread_attr_t.
 *              Use when startup latency is part of your deadline.
 *
 *  Gain:       The thread is never schedule at the wrong policy.
 *  Costs:      Manual join, extern "C" entry point, hand-rolled
 *              stop plumbing, RAII wrapper needed for the attr
 */

#include <cstdlib>
#include <fmt/core.h>

#include <chrono>
#include <exception>
#include <stdexcept>
#include <stop_token>
#include <system_error>
#include <thread>
#include <utility>

#include <pthread.h>
#include <sched.h>

#ifndef RT_STRICT_STARTUP
#define RT_STRICT_STARTUP 0
#endif

namespace {

using namespace std::chrono_literals;

constexpr auto kPeriod        = 100ms;
constexpr int  kMaxIterations = 60;
constexpr auto kRunFor        = kPeriod * (kMaxIterations + 1);  // 6.1s
constexpr auto kPrioBump = 10;

void check(int rc, const char *what) {
  if (rc != 0) {
    throw std::system_error{rc, std::generic_category(), what};
  }
}

int fifo_priority() { return sched_get_priority_min(SCHED_FIFO) + kPrioBump; }

constexpr const char *policy_name(int policy) noexcept {
  switch (policy) {
  case SCHED_FIFO:
    return "SCHED_FIFO";
  case SCHED_RR:
    return "SCHED_RR";
  case SCHED_OTHER:
    return "SCHED_OTHER";
  default:
    return "UNKNOWN";
  }
}

void report_current_schedule(const char *who) {
  int policy{0};
  sched_param param{};

  check(pthread_getschedparam(pthread_self(), &policy, &param),
        "pthread_getschedparam");

  fmt::print("{}: policy={} priority={}\n", who, policy_name(policy),
             param.sched_priority);
}

void print_eperm_hint() {
  fmt::print(stderr, "Hint: SCHED_FIFO needs CAP_SYS_NICE. Try sudo, or raise\n"
                     "      RLIMIT_RTPRIO (see /etc/security/limits.conf).\n");
}

/**
 *  Shared worker loop. Identical under both approaches - only how the thread
 *  got its policy differs.
 */
void worker_loop(std::stop_token stop, const char *who) {
  report_current_schedule(who);

  auto next = std::chrono::steady_clock::now();
  for (auto i = 1; i <= kMaxIterations && !stop.stop_requested(); ++i) {
    fmt::print("iteration {}\n", i);
    next += kPeriod;
    std::this_thread::sleep_until(next);
  }

  fmt::print("{}: stop requested, exiting cleanly\n", who);
}

/**
 *  Approach A: std::jthread + self-elevation
 */
void run_jthread_approach() {
  // An exception escaping a thread body calls std::terminate.
  // SO the boundary is noexcept and catched internally.
  auto entry = [](std::stop_token stop) noexcept {
    try {
      sched_param param{};
      param.sched_priority = fifo_priority();
      check(pthread_setschedparam(pthread_self(), SCHED_FIFO, &param),
            "pthread_setschedparam");

      worker_loop(std::move(stop), "jthread worker");
    } catch (const std::system_error &e) {
      fmt::print(stderr, "jthread worker: {}\n", e.what());
      if (e.code() == std::errc::operation_not_permitted)
        print_eperm_hint();
    } catch (const std::exception &e) {
      fmt::print(stderr, "jthread worker: {}\n", e.what());
    }
  };

  // jthread supplies stop_token automatically, and its destructor calls
  // request_stop() then join().
  std::jthread worker{entry};

  std::this_thread::sleep_for(kRunFor);
  fmt::print("main: stopping via jthread destructor\n");
}

/**
 *  Approach B: pthread_create + pthread_attr_t
 *
 *  RAII owner for pthread_attr_t. Note this throws on init failure unlike
 *  boost::thread::attributes, which uses BOOST_VERIFY and so ignores the error
 *  entirely under NDEBUG.
 */
class SchedAttr {
public:
  SchedAttr() { check(pthread_attr_init(&attr_), "pthread_attr_init"); }
  ~SchedAttr() { pthread_attr_destroy(&attr_); }

  SchedAttr(const SchedAttr &) = delete;
  SchedAttr &operator=(const SchedAttr &) = delete;

  // Without PTHREAD_EXPLICIT_SCHED the policy and priority below are ignored
  // and new thread simply inherits from its creator
  void set_fifo(int priority) {
    check(pthread_attr_setinheritsched(&attr_, PTHREAD_EXPLICIT_SCHED),
          "pthread_attr_setinheritsched");
    check(pthread_attr_setschedpolicy(&attr_, SCHED_FIFO),
          "pthread_attr_setschedpolicy");

    sched_param param{};
    param.sched_priority = priority;
    check(pthread_attr_setschedparam(&attr_, &param),
          "pthread_attr_setschedparam");

    verify_fifo(priority);
  }

  const pthread_attr_t *get() const noexcept { return &attr_; }

private:
  // Set-then-verify: a successful setter call does not prove the intended
  // state was reached (e.g. calling the wrong setter whose argument happens
  // to be a valid value for it). Read everything back through the getters.
  void verify_fifo(int priority) const {
    int inherit{};
    check(pthread_attr_getinheritsched(&attr_, &inherit),
          "pthread_attr_getinheritsched");
    if (inherit != PTHREAD_EXPLICIT_SCHED) {
      throw std::logic_error{"attr verify: inheritsched is not EXPLICIT"};
    }

    int policy{};
    check(pthread_attr_getschedpolicy(&attr_, &policy),
          "pthread_attr_getschedpolicy");
    if (policy != SCHED_FIFO) {
      throw std::logic_error{fmt::format(
          "attr verify: policy is {}, expected SCHED_FIFO",
          policy_name(policy))};
    }

    sched_param param{};
    check(pthread_attr_getschedparam(&attr_, &param),
          "pthread_attr_getschedparam");
    if (param.sched_priority != priority) {
      throw std::logic_error{fmt::format(
          "attr verify: priority is {}, expected {}",
          param.sched_priority, priority)};
    }
  }

  pthread_attr_t attr_{};
};

// stop_token still works without jthread, it just has to be passed by hand.
struct WorkerArgs {
  std::stop_token stop;
};

// pthread_create is specific to take a C-linkage function pointer. C++
// linkage works on every real implementation but is formally UB.
extern "C" void *pthread_entry(void *arg) noexcept {
  auto *args = static_cast<WorkerArgs *>(arg);
  try {
    // No elevation needed, the thread was born SCHED_FIFO.
    worker_loop(args->stop, "pthread_worker");
  } catch (const std::exception &e) {
    fmt::print(stderr, "pthread_entry: {}\n", e.what());
  }
  return nullptr;
}

void run_pthread_attr_approach() {
  SchedAttr attr;
  attr.set_fifo(fifo_priority());

  std::stop_source source;
  WorkerArgs args{source.get_token()};

  pthread_t thread{};
  // If this throws EPERM, the thread was never created at all, whereas
  // Approach A creates the thread and only then discovers it cannot elevate
  check(pthread_create(&thread, attr.get(), &pthread_entry, &args),
        "pthread_create");

  std::this_thread::sleep_for(kRunFor);
  fmt::print("main: requesting stop, then joining\n");

  source.request_stop();
  check(pthread_join(thread, nullptr), "pthread_join");
}

} // namespace

int main([[maybe_unused]] int argc, [[maybe_unused]] char *argv[]) {
  // A plain if on a constexpr value: the complier folds it, but BOTH
  // branches are still type-checked and compiled. Preprocessor #if or
  // commeting one out would let the unused path silently break.
  constexpr bool strict_startup = RT_STRICT_STARTUP;

  try {
    if constexpr (strict_startup) {
      fmt::print("=== Approach B: pthread_create + attr "
                 "(policy set at creation) ===\n");
      run_pthread_attr_approach();
    } else {
      fmt::print("=== Approach A: std::jthread ==="
                 "(thread elevates itself)\n");
      run_jthread_approach();
    }
  } catch (const std::system_error& e) {
    fmt::print(stderr, "main: {}\n", e.what());
    if (e.code() == std::errc::operation_not_permitted) {
      print_eperm_hint();
    }
    return EXIT_FAILURE;
  } catch (const std::exception& e) {
    fmt::print(stderr, "main: {}\n", e.what());
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
