// Stress tests for SpscRing

// A producer and a consumer on two different cores, a ring small enough to be
// full and empty all the time, and every message checked for order, loss,
// duplication and tearing. Build in tsan preset, ThreadSanitizer also
// checks every access against the ring's release/acquire pairs, which a
// passing run on x86 alone connot prove: its strong memory model hides most
// odering mistakes.

// HFT_STRESS_SECONDS sets how long the randomized test runs (default 1, for
// CI); use minutes for a soak run.

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "hft/common/clock.hpp"
#include "hft/common/cpu.hpp"
#include "hft/core/spsc_ring.hpp"

namespace {

using hft::core::SpscRing;

#if defined(__SANITIZE_THREAD__) // GCC
#define HFT_UNDER_TSAN 1
#elif defined(__has_feature) // Clang
#if __has_feature(thread_sanitizer)
#define HFT_UNDER_TSAN 1
#endif
#endif

// a lost message must fail, not hang
constexpr std::int64_t kTimeoutNs = 120'000'000'000;

constexpr std::uint64_t checksum(std::uint64_t seq) {
  return seq * 0x9E3779B97F4A7C15ull;
}
// Two different cores for producer and consumer: performance cores first,
// and not the first CPU, which the OS uses most. Recorded in the test
// output; a refused pin does not fail the test.
struct TwoCores {
  hft::ThreadPlacement producer, consumer;
};

TwoCores two_cores() {
  std::vector<int> cpus = hft::performance_cpus();
  if (cpus.size() < 3) {
    cpus = hft::allowed_cpus();
  }

  TwoCores placement;
  if (cpus.size() >= 3) {
    placement.producer.cpu = cpus[1];
    placement.consumer.cpu = cpus[2];
  }
  return placement;
}

void record_placement(const hft::PlacedThread &producer,
                      const hft::PlacedThread &consumer,
                      const TwoCores &wanted) {
  if (!wanted.producer.cpu || !wanted.consumer.cpu) {
    ::testing::Test::RecordProperty("pinning", "not available here");
    return;
  }
  ::testing::Test::RecordProperty(
      "pinning", "producer cpu " + std::to_string(*wanted.producer.cpu) +
                     (producer.pinned.ok() ? " ok" : " refused") +
                     ", consumer cpu " + std::to_string(*wanted.consumer.cpu) +
                     (consumer.pinned.ok() ? " ok" : " refused"));
}

// 1. Flat out

struct Message {
  std::uint64_t seq;
  std::uint64_t check; // derived from seq: a torn read breaks it
};

#if defined(HFT_UNDER_TSAN)
constexpr std::uint64_t kMessages = 200'000; // ThreadSanitizer is 5-15x slower
#else
constexpr std::uint64_t kMessages = 5'000'000;
#endif

TEST(SpscRingStress, DeliversEveryMessageOnceAndInOrder) {
  auto ring = std::make_unique<SpscRing<Message, 64>>();
  const TwoCores cores = two_cores();
  std::uint64_t received = 0, out_of_order = 0, torn = 0;

  auto consumer =
      hft::start_placed_thread(cores.consumer, [&](std::stop_token) {
        std::uint64_t expected = 0;
        const std::int64_t deadline = hft::steady_ns() + kTimeoutNs;
        while (expected < kMessages) {
          const Message *m = ring->front();
          if (m == nullptr) {
            if (hft::steady_ns() > deadline) {
              break; // only checked while waiting
            } else {
              continue;
            }
          }
          if (m->seq != expected) {
            ++out_of_order;
          }
          if (m->check != checksum(m->seq)) {
            ++torn;
          }
          expected = m->seq + 1;
          ++received;
          ring->pop();
        }
      });

  auto producer =
      hft::start_placed_thread(cores.producer, [&](std::stop_token) {
        const std::int64_t deadline = hft::steady_ns() + kTimeoutNs;
        for (std::uint64_t seq = 0; seq < kMessages;) {
          if (ring->try_push(Message{seq, checksum(seq)})) {
            ++seq;
          } else if (hft::steady_ns() > deadline) {
            break;
          }
        }
      });
  producer.thread.join();
  consumer.thread.join();
  record_placement(producer, consumer, cores);

  EXPECT_EQ(received, kMessages);
  EXPECT_EQ(out_of_order, 0u);
  EXPECT_EQ(torn, 0u);
  EXPECT_EQ(ring->size_approx(), 0u);
}

// 2. Random burst and stalls

// A payload that counts its live copies, so a message the ring constructs
// twice, or never destorys, shows up at the end
struct Token {
  static inline std::atomic<long> alive{0};
  Token() noexcept { alive.fetch_add(1, std::memory_order_relaxed); }
  Token(const Token &) noexcept {
    alive.fetch_add(1, std::memory_order_relaxed);
  }
  Token &operator=(const Token &) noexcept = default;
  ~Token() { alive.fetch_sub(1, std::memory_order_relaxed); }
};

struct Tracked {
  std::uint64_t seq = 0;
  std::uint64_t check = 0;
  Token token;
};

double stress_seconds() {
  const char *text = std::getenv("HFT_STRESS_SECONDS");
  return text != nullptr ? std::strtod(text, nullptr) : 1.0;
}

template <std::size_t Capacity> void random_burst_and_stalls() {
  const auto duration_ns = static_cast<std::int64_t>(stress_seconds() * 1e9);
  {
    auto ring = std::make_unique<SpscRing<Tracked, Capacity>>();
    const TwoCores cores = two_cores();
    std::atomic<bool> done{false};
    std::atomic<std::uint64_t> sent{0};
    std::uint64_t received = 0, out_of_order = 0, torn = 0;

    auto consumer =
        hft::start_placed_thread(cores.consumer, [&](std::stop_token) {
          std::mt19937_64 rng(2);
          std::uint64_t expected = 0;

          const auto check = [&](const Tracked &m) {
            if (m.seq != expected) {
              ++out_of_order;
            }
            if (m.check != checksum(m.seq)) {
              ++torn;
            }
            expected = m.seq + 1;
            ++received;
          };

          const std::int64_t deadline =
              hft::steady_ns() + duration_ns + kTimeoutNs;
          while (!(done.load(std::memory_order_acquire) &&
                   received == sent.load(std::memory_order_acquire))) {
            if (hft::steady_ns() > deadline) {
              break;
            }
            const auto batch = rng() % (2 * Capacity) + 1;
            const bool in_place = rng() % 2 == 0;
            for (std::uint64_t i = 0; i < batch; ++i) {
              if (in_place) {
                const Tracked *m = ring->front();
                if (m == nullptr) {
                  break;
                }
                check(*m);
                ring->pop();
              } else {
                Tracked m;
                if (!ring->try_pop(m)) {
                  break;
                }
                check(m);
              }
            }
            for (auto spin = rng() % 64; spin > 0; --spin) {
              std::atomic_signal_fence(std::memory_order_seq_cst);
            }
          }
        });

    auto producer =
        hft::start_placed_thread(cores.producer, [&](std::stop_token) {
          std::mt19937_64 rng(1);
          std::uint64_t seq = 0;
          const std::int64_t end = hft::steady_ns() + duration_ns;
          while (hft::steady_ns() < end) {
            const auto burst = rng() % (2 * Capacity) + 1;
            for (std::uint64_t i = 0; i < burst; ++i) {
              Tracked m;
              m.seq = seq;
              m.check = checksum(seq);
              if (!ring->try_push(m)) {
                break;
              }
              ++seq;
            }
            for (auto spin = rng() % 64; spin > 0; --spin) {
              std::atomic_signal_fence(std::memory_order_seq_cst);
            }
          }
          sent.store(seq, std::memory_order_release);
          done.store(true, std::memory_order_release);
        });

    producer.thread.join();
    consumer.thread.join();
    record_placement(producer, consumer, cores);

    EXPECT_GT(sent.load(), 0u);
    EXPECT_EQ(received, sent.load());
    EXPECT_EQ(out_of_order, 0u);
    EXPECT_EQ(torn, 0u);
    ::testing::Test::RecordProperty("message", std::to_string(received));
  }
  // every copy the ring made was destroyed exactly once
  EXPECT_EQ(Token::alive.load(), 0);
}

TEST(SpscRingStress, SurvivesRandomBurstsAndStallsWithTwoSlots) {
  random_burst_and_stalls<2>();
}

TEST(SpscRingStress, SurvivesRandomBurstsAndStallsWith64Slots) {
  random_burst_and_stalls<64>();
}

} // namespace
