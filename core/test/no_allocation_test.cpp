// The hot path allocates nothing: proved, not promised.

// This test binary replaces the global operator new to count every heap
// allocation, then runs each core structure's hot-path operations inside a
// counting window. Construction may allocate (it happens at start-up); the
// operations a trading day repeats must not. It is a separate executable
// because replacing operator new affects the whole programme.

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <new>

#include "hft/common/hugepages.hpp"
#include "hft/core/bump_arena.hpp"
#include "hft/core/byte_reader.hpp"
#include "hft/core/order_store.hpp"
#include "hft/core/price_levels.hpp"
#include "hft/core/spsc_ring.hpp"

namespace {

std::atomic<std::uint64_t> g_allocations{0};

void *counted_malloc(std::size_t size) noexcept {
  g_allocations.fetch_add(1, std::memory_order_relaxed);
  return std::malloc(size == 0 ? 1 : size);
}

} // namespace

void *operator new(std::size_t size) {
  if (void *p = counted_malloc(size)) {
    return p;
  }
  throw std::bad_alloc();
}
void *operator new[](std::size_t size) {
  if (void *p = counted_malloc(size)) {
    return p;
  }
  throw std::bad_alloc();
}
void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  return counted_malloc(size);
}
void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
  return counted_malloc(size);
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { std::free(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept {
  std::free(p);
}

namespace {

template <class F> std::uint64_t allocations_during(F &&body) {
  const std::uint64_t before = g_allocations.load();
  body();
  return g_allocations.load() - before;
}

TEST(NoAllocation, TheCounterSeesAnAllocation) {
  // A direct call: the compile may remove a new-expression it can see is unused
  EXPECT_EQ(allocations_during([] { ::operator delete(::operator new(16)); }),
            1u);
}

TEST(NoAllocation, SpscRingPushAndPop) {
  auto ring = std::make_unique<hft::core::SpscRing<std::uint64_t, 1024>>();
  EXPECT_EQ(allocations_during([&] {
              for (std::uint64_t i = 0; i < 100'000; ++i) {
                ring->try_push(i);
                std::uint64_t out = 0;
                ring->try_pop(out);
              }
            }),
            0u);
}

TEST(NoAllocation, BumpArenaAllocateAndReset) {
  auto memory = hft::HugePageBuffer::allocate(1 << 20);
  hft::core::BumpArena arena(memory.bytes());
  EXPECT_EQ(allocations_during([&] {
              for (int round = 0; round < 1000; ++round) {
                for (int i = 0; i < 100; ++i) {
                  (void)arena.make<std::uint64_t>(std::uint64_t{1});
                }
                arena.reset();
              }
            }),
            0u);
}

TEST(NoAllocation, OrderStoreInsertFindErase) {
  hft::core::OrderStore store(10'000);
  EXPECT_EQ(allocations_during([&] {
              for (std::uint64_t id = 0; id < 100'000; ++id) {
                hft::core::Order o;
                o.id = id;
                (void)store.insert(o);
                (void)store.find(id);
                if (id >= 5'000) {
                  store.erase(id - 5'000);
                }
              }
            }),
            0u);
}

TEST(NoAllocation, PriceLevelsInsertUpdateErase) {
  auto bids =
      std::make_unique<hft::core::PriceLevels<hft::core::Side::buy, 1024>>();
  EXPECT_EQ(allocations_during([&] {
              for (std::int64_t i = 0; i < 100'000; ++i) {
                const std::int64_t price = 10'000 + (i * 7919) % 500;
                bids->level(bids->find_or_insert(price)).quantity += 1;
                if (i % 3 == 0) {
                  bids->erase(price);
                }
              }
            }),
            0u);
}

TEST(NoAllocation, ByteReaderParseLoop) {
  std::array<std::byte, 4096> buffer{}; // zeros: 1365 empty messages of type 0
  std::uint64_t checksum = 0;
  EXPECT_EQ(allocations_during([&] {
              for (int pass = 0; pass < 1000; ++pass) {
                hft::core::ByteReader r(buffer);
                for (;;) {
                  const auto type = r.u8();
                  const auto payload = r.bytes(r.le16());
                  if (r.failed()) {
                    break;
                  }
                  checksum += type + payload.size();
                }
              }
            }),
            0u);
  EXPECT_EQ(checksum, 0u);
}

} // namespace
