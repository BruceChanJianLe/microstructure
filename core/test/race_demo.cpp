// race_demo: a ring with one deliberate bug, for ThreadSanitizer to catch

// The producer publishes each element with a relaxed store instead of a
// release store, so nothing orders its write of the slot before the
// consumer's read of it. On x86 this programme almost always "works": the
// hardware happens not to reorder those stores. ThreadSanitizer reasons
// about the C++ memory model instead of the hardware, and reports the data
// race on every run:

// cmake --workflow --preset tsan
// ./build/tsan/core/hft_core_race_demo # ThreadSanitizer: data race

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <thread>

#if defined(__SANITIZE_THREAD__) // GCC
#define HFT_UNDER_TSAN 1
#elif defined(__has_feature) // Clang
#if __has_feature(thread_sanitizer)
#define HFT_UNDER_TSAN 1
#endif
#endif

namespace {

constexpr std::size_t kCapacity = 64;

struct RelaxedRing {
  std::uint64_t slots[kCapacity] = {};
  alignas(128) std::atomic<std::size_t> tail{0};
  alignas(128) std::atomic<std::size_t> head{0};

  bool try_push(std::uint64_t value) {
    const std::size_t t = tail.load(std::memory_order_relaxed);
    if (t - head.load(std::memory_order_acquire) == kCapacity) {
      return false;
    }
    slots[t % kCapacity] = value;
    tail.store(t + 1, std::memory_order_release);
    return true;
  }

  bool try_pop(std::uint64_t &out) {
    const std::size_t h = head.load(std::memory_order_relaxed);
    if (h == tail.load(std::memory_order_acquire)) {
      return false;
    }
    out = slots[h % kCapacity]; // may read the slot before the producer's write
    head.store(h + 1, std::memory_order_release);
    return true;
  }
};

} // namespace

int main() {
  constexpr std::uint64_t kMessages = 100'000;
  RelaxedRing ring;
  std::uint64_t wrong = 0;
  std::thread consumer([&] {
    for (std::uint64_t expected = 0; expected < kMessages;) {
      std::uint64_t v = 0;
      if (!ring.try_pop(v)) {
        continue;
      }
      if (v != expected) {
        ++wrong;
      }
      ++expected;
    }
  });

  for (std::uint64_t i = 0; i < kMessages;) {
    if (ring.try_push(i)) {
      ++i;
    }
  }

  consumer.join();
  std::printf("race_demo: %llu messages, %llu seen out of order or stale\n",
              static_cast<unsigned long long>(kMessages),
              static_cast<unsigned long long>(wrong));
#if defined(HFT_UNDER_TSAN)
  std::printf(
      "race_demo: the data race reported above is the expected result\n");
#else
  std::printf("race_demo: looked fine? Run the tsan preset's build: "
              "ThreadSanitizer reports the race\n");
#endif
  return 0;
}
