// What allocating up front is worth

// Allocate/*     64 small objects, then free them all: new/delete one at
//                a time, or a BumpArena and one reset()
//
// OrderChurn/*   a book of N live orders; each iteration adds one order
//                and cancels another: OrderStore (pool + id index)
//                against std::unordered_map, which allocates a node per
//                order. Fifo cancels the oldest order; Random cancels a
//                random live one, as real books mostly do.

#include <benchmark/benchmark.h>

#include <cstdint>
#include <random>
#include <unordered_map>
#include <vector>

#include "hft/common/hugepages.hpp"
#include "hft/core/bump_arena.hpp"
#include "hft/core/order_store.hpp"

namespace {

using hft::core::Order;

struct Small {
  std::uint64_t a, b, c, d;
};

void BM_AllocateNewDelete(benchmark::State &state) {
  Small *objects[64];
  for (auto _ : state) {
    for (auto *&p : objects) {
      p = new Small{1, 2, 3, 4};
    }
    benchmark::DoNotOptimize(objects);
    for (auto *p : objects) {
      delete p;
    }
  }
  state.SetItemsProcessed(state.iterations() * 64);
}
BENCHMARK(BM_AllocateNewDelete)->Name("Allocate/New_Delete");

void BM_AllocateArena(benchmark::State &state) {
  auto memory = hft::HugePageBuffer::allocate(64 * sizeof(Small));
  hft::core::BumpArena arena(memory.bytes());
  Small *objects[64];
  for (auto _ : state) {
    for (auto *&p : objects) {
      p = arena.make<Small>(Small{1, 2, 3, 4});
    }
    benchmark::DoNotOptimize(objects);
    arena.reset();
  }
  state.SetItemsProcessed(state.iterations() * 64);
}
BENCHMARK(BM_AllocateArena)->Name("Allocate/BumpArena");

Order order(std::uint64_t id) {
  Order o;
  o.id = id;
  o.price = 10'000 + static_cast<std::int64_t>(id % 64);
  o.quantity = 100;
  return o;
}

// The ids to cancel: the oldest each time (fifo), or a random live one.
class CancelPicker {
public:
  CancelPicker(std::uint64_t live, bool random)
      : random_(random), live_ids_(live) {
    for (std::uint64_t id = 0; id < live; ++id) {
      live_ids_[id] = id;
    }
  }

  // The id to cancel now, given that `added` was just added.
  std::uint64_t pick(std::uint64_t added) {
    if (!random_) {
      return added - live_ids_.size();
    }
    const std::size_t i = rng_() % live_ids_.size();
    const std::uint64_t victim = live_ids_[i];
    live_ids_[i] = added;
    return victim;
  }

private:
  bool random_;
  std::vector<std::uint64_t> live_ids_;
  std::mt19937_64 rng_{7};
};

template <bool Random> void BM_OrderChurnStore(benchmark::State &state) {
  const auto live = static_cast<std::uint64_t>(state.range(0));
  hft::core::OrderStore store(live + 1);
  for (std::uint64_t id = 0; id < live; ++id) {
    (void)store.insert(order(id));
  }
  CancelPicker cancels(live, Random);
  std::uint64_t next = live;
  for (auto _ : state) {
    benchmark::DoNotOptimize(store.insert(order(next)));
    benchmark::DoNotOptimize(store.erase(cancels.pick(next)));
    ++next;
  }
  state.SetItemsProcessed(state.iterations());
}

template <bool Random> void BM_OrderChurnMap(benchmark::State &state) {
  const auto live = static_cast<std::uint64_t>(state.range(0));
  std::unordered_map<std::uint64_t, Order> map;
  for (std::uint64_t id = 0; id < live; ++id) {
    map.emplace(id, order(id));
  }
  CancelPicker cancels(live, Random);
  std::uint64_t next = live;
  for (auto _ : state) {
    benchmark::DoNotOptimize(map.emplace(next, order(next)));
    benchmark::DoNotOptimize(map.erase(cancels.pick(next)));
    ++next;
  }
  state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_OrderChurnStore<false>)
    ->Name("OrderChurn/Fifo/OrderStore")
    ->RangeMultiplier(10)
    ->Range(1'000, 1'000'000);
BENCHMARK(BM_OrderChurnMap<false>)
    ->Name("OrderChurn/Fifo/unordered_map")
    ->RangeMultiplier(10)
    ->Range(1'000, 1'000'000);
BENCHMARK(BM_OrderChurnStore<true>)
    ->Name("OrderChurn/Random/OrderStore")
    ->RangeMultiplier(10)
    ->Range(1'000, 1'000'000);
BENCHMARK(BM_OrderChurnMap<true>)
    ->Name("OrderChurn/Random/unordered_map")
    ->RangeMultiplier(10)
    ->Range(1'000, 1'000'000);

} // namespace
