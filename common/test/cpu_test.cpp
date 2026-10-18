#include "hft/common/cpu.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <thread>

#if defined(__linux__)
#include <unistd.h>
#endif

namespace {

using hft::OsStatus;
using hft::SchedPolicy;

constexpr bool kLinux =
#if defined(__linux__)
    true;
#else
    false;
#endif

bool can_go_realtime(int priority) {
#if defined(__linux__)
  return geteuid() == 0 || hft::rtprio_limit() >= priority;
#else
  (void)priority;
  return false;
#endif
}

TEST(ParseCpuList, ReadsRangesAndSingles) {
  EXPECT_EQ(hft::parse_cpu_list("0-3"), (std::vector<int>{0, 1, 2, 3}));
  EXPECT_EQ(hft::parse_cpu_list("0-1,8,10-11\n"),
            (std::vector<int>{0, 1, 8, 10, 11}));
  EXPECT_EQ(hft::parse_cpu_list("5,1,5"), (std::vector<int>{1, 5}));
  EXPECT_TRUE(hft::parse_cpu_list("").empty());
  EXPECT_TRUE(hft::parse_cpu_list("\n").empty());
}

TEST(FormatCpuList, CompactsRangesAndRoundTrips) {
  EXPECT_EQ(hft::format_cpu_list({0, 1, 2, 3, 8, 10, 11}), "0-3,8,10-11");
  EXPECT_EQ(hft::format_cpu_list({5}), "5");
  EXPECT_EQ(hft::format_cpu_list({}), "");
  EXPECT_EQ(hft::format_cpu_list({3, 1, 2, 2}), "1-3");
  EXPECT_EQ(hft::parse_cpu_list(hft::format_cpu_list({0, 2, 3, 4, 9})),
            (std::vector<int>{0, 2, 3, 4, 9}));
}

TEST(ParseCpuList, RejectsMalformedLists) {
  for (const char *bad : {"a", "1-", "-1", "3-1", "1,,2", "1,", "1 2"}) {
    EXPECT_THROW((void)hft::parse_cpu_list(bad), std::invalid_argument) << bad;
  }
}

TEST(Cpu, ReportsAllowedCpusAndWhereWeRun) {
  if (!kLinux)
    GTEST_SKIP() << "Linux only";
  const auto cpus = hft::allowed_cpus();
  ASSERT_FALSE(cpus.empty());
  const int here = hft::current_cpu();
  EXPECT_NE(std::find(cpus.begin(), cpus.end(), here), cpus.end());
}

TEST(Cpu, PinsTheCallingThread) {
  if (!kLinux) {
    EXPECT_EQ(hft::pin_current_thread(0).status, OsStatus::unsupported);
    GTEST_SKIP() << "Linux only";
  }
  const int target = hft::allowed_cpus().back();
  std::thread worker([target] {
    const auto result = hft::pin_current_thread(target);
    ASSERT_TRUE(result.ok()) << result.detail;
    std::this_thread::yield();
    EXPECT_EQ(hft::current_cpu(), target);
    EXPECT_EQ(hft::allowed_cpus(), std::vector<int>{target});
  });
  worker.join();
}

TEST(Cpu, RejectsCpusThatDoNotExist) {
  if (!kLinux)
    GTEST_SKIP() << "Linux only";
  EXPECT_EQ(hft::pin_current_thread(-1).status, OsStatus::invalid_argument);
  std::thread worker([] {
    const auto result = hft::pin_current_thread(1000);
    EXPECT_EQ(result.status, OsStatus::invalid_argument);
    EXPECT_FALSE(result.detail.empty());
  });
  worker.join();
}

TEST(Realtime, RejectsPrioritiesOutsideOneToNinetyNine) {
  if (!kLinux)
    GTEST_SKIP() << "Linux only";
  EXPECT_EQ(hft::make_current_thread_realtime(0).status,
            OsStatus::invalid_argument);
  EXPECT_EQ(hft::make_current_thread_realtime(100).status,
            OsStatus::invalid_argument);
}

// The priority belongs to the worker thread, and
// main() keeps normal scheduling. Without privileges the request is refused
// cleanly instead of aborting.
TEST(Realtime, AppliesToTheWorkerThreadOnly) {
  if (!kLinux)
    GTEST_SKIP() << "Linux only";
  constexpr int kPriority = 10;
  std::atomic<int> seen_policy{-1};
  std::atomic<int> seen_priority{-1};
  auto placed = hft::start_placed_thread(
      {.cpu = std::nullopt, .fifo_priority = kPriority}, [&](std::stop_token) {
        const auto sched = hft::current_thread_sched();
        seen_policy = static_cast<int>(sched.policy);
        seen_priority = sched.priority;
      });
  placed.thread.join();

  if (can_go_realtime(kPriority)) {
    ASSERT_TRUE(placed.realtime.ok()) << placed.realtime.detail;
    EXPECT_EQ(seen_policy.load(), static_cast<int>(SchedPolicy::fifo));
    EXPECT_EQ(seen_priority.load(), kPriority);
  } else {
    EXPECT_EQ(placed.realtime.status, OsStatus::permission_denied);
    EXPECT_NE(placed.realtime.detail.find("RLIMIT_RTPRIO"), std::string::npos);
    EXPECT_EQ(seen_policy.load(), static_cast<int>(SchedPolicy::other));
  }
  EXPECT_EQ(hft::current_thread_sched().policy, SchedPolicy::other)
      << "main() must stay normal";
}

TEST(PlacedThread, PinsBeforeTheBodyRuns) {
  if (!kLinux)
    GTEST_SKIP() << "Linux only";
  const int target = hft::allowed_cpus().front();
  std::atomic<int> ran_on{-1};
  auto placed = hft::start_placed_thread(
      {.cpu = target, .fifo_priority = std::nullopt},
      [&](std::stop_token) { ran_on = hft::current_cpu(); });
  placed.thread.join();
  ASSERT_TRUE(placed.pinned.ok()) << placed.pinned.detail;
  EXPECT_TRUE(placed.realtime.ok())
      << "nothing was requested, so nothing failed";
  EXPECT_EQ(ran_on.load(), target);
}

TEST(PlacedThread, PassesTheStopToken) {
  std::atomic<bool> stopped{false};
  auto placed = hft::start_placed_thread({}, [&](std::stop_token stop) {
    while (!stop.stop_requested())
      std::this_thread::yield();
    stopped = true;
  });
  placed.thread.request_stop();
  placed.thread.join();
  EXPECT_TRUE(stopped.load());
}

} // namespace
