// To explore SPSC ring's layout and memory orderings advantage

// Two threas on two cores pass messages through rings:
//
//   PingPong    one message goes there and back: the core-to-core round trip
//   Throughput  one thread pushes as fast as it can, the other pops

// Each runs on three rings:
//
//   NaiveRing   Both counters on one cache line, every access sequentially
//               consistent, and each side reads the other's counter every time
//
//   PaddedRing  The counters on separate lines, release/acquire,
//               but still reading the other side's counter every time
//
//   SpscRing    Our implementation, separate lines plus a cached copy of the
//               other side's counter, refreshed only when full or empty

#include <benchmark/benchmark.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "hft/common/cpu.hpp"
#include "hft/core/spsc_ring.hpp"

namespace {

template <class T, std::size_t Capacity> class NaiveRing {
public:
  bool try_push(const T &value) {
    const std::size_t tail = tail_.load();
    if (tail - head_.load() == Capacity) {
      return false;
    }
    slot_[tail % Capacity] = value;
    tail_.store(tail + 1);
    return true;
  }

  bool try_pop(T &out) {
    const std::size_t head = head_.load();
    if (head == tail_.load()) {
      return false;
    }
    out = slot_[head % Capacity];
    head_.store(head + 1);
    return true;
  }

private:
  std::atomic<std::size_t> head_{0};
  std::atomic<std::size_t> tail_{0};
  T slot_[Capacity]{};
};

template <class T, std::size_t Capacity> class PaddedRing {
public:
  bool try_push(const T &value) {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    if (tail - head_.load(std::memory_order_acquire) == Capacity) {
      return false;
    }
    slots_[tail & (Capacity - 1)] = value;
    tail_.store(tail + 1, std::memory_order_relaxed);
    return true;
  }

  bool try_pop(T &out) {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    if (head == tail_.load(std::memory_order_acquire)) {
      return false;
    }
    out = slots_[head & (Capacity - 1)];
    head_.store(head + 1, std::memory_order_release);
    return true;
  }

private:
  alignas(hft::core::kNoFalseSharing) std::atomic<std::size_t> head_{0};
  alignas(hft::core::kNoFalseSharing) std::atomic<std::size_t> tail_{0};
  alignas(hft::core::kNoFalseSharing) T slots_[Capacity]{};
};

std::vector<int> bench_cpu() {
  std::vector<int> cpus = hft::performance_cpus();
  if (cpus.size() < 3) {
    cpus = hft::allowed_cpus();
  }
  if (cpus.size() >= 3) {
    return {cpus[1], cpus[2]};
  }
  return {};
}

void place_main_thread(benchmark::State &state, const std::vector<int> &cpus) {
  if (cpus.empty()) {
    state.SetLabel("not pinned");
    return;
  }

  const auto pinned = hft::pin_current_thread(cpus[0]);
  state.SetLabel(pinned.ok() ? "cpus " + std::to_string(cpus[0]) + "," +
                                   std::to_string(cpus[1])
                             : "pinning failed");
}

hft::ThreadPlacement other_cpu(const std::vector<int> &cpus) {
  hft::ThreadPlacement p;
  if (!cpus.empty())
    p.cpu = cpus[1];
  return p;
}

template <class Ring> void BM_PingPong(benchmark::State &state) {
  auto there = std::make_unique<Ring>();
  auto back = std::make_unique<Ring>();
  const std::vector<int> cpus = bench_cpu();
  place_main_thread(state, cpus);

  auto echo =
      hft::start_placed_thread(other_cpu(cpus), [&](std::stop_token stop) {
        std::uint64_t v = 0;
        while (!stop.stop_requested()) {
          if (there->try_pop(v)) {
            while (!back->try_push(v)) {
            }
          }
        }
      });

  std::uint64_t seq = 0, got = 0;
  for (auto _ : state) {
    while (!there->try_push(seq)) {
    }
    while (!back->try_pop(got)) {
    }
    ++seq;
  }
  benchmark::DoNotOptimize(got);
  echo.thread.request_stop();
  echo.thread.join();
}

template <class Ring> void BM_Throughput(benchmark::State &state) {
  auto ring = std::make_unique<Ring>();
  const std::vector<int> cpus = bench_cpu();
  place_main_thread(state, cpus);
  auto producer =
      hft::start_placed_thread(other_cpu(cpus), [&](std::stop_token stop) {
        std::uint64_t seq = 0;
        while (!stop.stop_requested()) {
          if (ring->try_pop(seq)) {
            ++seq;
          }
        }
      });

  std::uint64_t got = 0;
  for (auto _ : state) {
    while (!ring->try_pop(got)) {
    }
  }
  benchmark::DoNotOptimize(got);
  state.SetItemsProcessed(state.iterations());
  producer.thread.request_stop();
  producer.thread.join();
}

using Ring = hft::core::SpscRing<std::uint64_t, 1024>;
using Naive = NaiveRing<std::uint64_t, 1024>;
using Padded = PaddedRing<std::uint64_t, 1024>;

BENCHMARK(BM_PingPong<Ring>)->Name("PingPong/SpscRing")->UseRealTime();
BENCHMARK(BM_PingPong<Padded>)->Name("PingPong/PaddedRing")->UseRealTime();
BENCHMARK(BM_PingPong<Naive>)->Name("PingPong/NaiveRing")->UseRealTime();
BENCHMARK(BM_Throughput<Ring>)->Name("Throughput/SpscRing")->UseRealTime();
BENCHMARK(BM_Throughput<Padded>)->Name("Throughput/PaddedRing")->UseRealTime();
BENCHMARK(BM_Throughput<Naive>)->Name("Throughput/NaiveRing")->UseRealTime();

} // namespace
