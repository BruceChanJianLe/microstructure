// BumpArena, ObjectPool, IdIndex and OrderStore.
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include "hft/core/bump_arena.hpp"
#include "hft/core/id_index.hpp"
#include "hft/core/object_pool.hpp"
#include "hft/core/order_store.hpp"

namespace {

using hft::core::BumpArena;
using hft::core::IdIndex;
using hft::core::ObjectPool;
using hft::core::Order;
using hft::core::OrderStore;

bool aligned(const void *p, std::size_t alignment) {
  return reinterpret_cast<std::uintptr_t>(p) % alignment == 0;
}

// ---- BumpArena -------------------------------------------------------------

TEST(BumpArena, HandsOutAlignedMemoryInOrder) {
  alignas(64) std::array<std::byte, 1024> buffer{};
  BumpArena arena(buffer);
  void *a = arena.allocate(3, 1);
  void *b = arena.allocate(8, 8);
  void *c = arena.allocate(16, 64);
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  ASSERT_NE(c, nullptr);
  EXPECT_EQ(a, buffer.data());
  EXPECT_EQ(b, buffer.data() + 8); // 3 bytes, then padding up to 8
  EXPECT_TRUE(aligned(c, 64));
  EXPECT_EQ(arena.used(), 80u);
}

TEST(BumpArena, ReturnsNullWhenFullInsteadOfAllocating) {
  alignas(64) std::array<std::byte, 64> buffer{};
  BumpArena arena(buffer);
  EXPECT_NE(arena.allocate(64, 1), nullptr);
  EXPECT_EQ(arena.allocate(1, 1), nullptr);
  EXPECT_EQ(arena.used(), 64u);
}

TEST(BumpArena, NeverOverflowsOnHugeRequests) {
  alignas(64) std::array<std::byte, 64> buffer{};
  BumpArena arena(buffer);
  ASSERT_NE(arena.allocate(1, 1), nullptr);
  EXPECT_EQ(arena.allocate(std::numeric_limits<std::size_t>::max(), 1),
            nullptr);
  EXPECT_EQ(arena.allocate(8, std::size_t{1} << 20),
            nullptr); // alignment beyond the buffer
  EXPECT_TRUE(arena
                  .make_array<std::uint64_t>(
                      std::numeric_limits<std::size_t>::max() / 4)
                  .empty());
  EXPECT_EQ(arena.used(), 1u); // failed requests change nothing
}

TEST(BumpArena, ResetStartsAgainFromTheBeginning) {
  alignas(64) std::array<std::byte, 256> buffer{};
  BumpArena arena(buffer);
  auto *first = arena.make<std::uint64_t>(7u);
  ASSERT_NE(first, nullptr);
  arena.reset();
  EXPECT_EQ(arena.used(), 0u);
  EXPECT_EQ(arena.make<std::uint64_t>(9u), first); // the same memory again
}

TEST(BumpArena, MakesValueInitialisedArrays) {
  alignas(64) std::array<std::byte, 256> buffer;
  std::memset(buffer.data(), 0xAB, buffer.size());
  BumpArena arena(buffer);
  const auto values = arena.make_array<std::uint32_t>(10);
  ASSERT_EQ(values.size(), 10u);
  for (const auto v : values) {
    EXPECT_EQ(v, 0u);
  }
}

TEST(BumpArena, WorksOnAHugePageBuffer) {
  auto memory = hft::HugePageBuffer::allocate(1 << 20);
  BumpArena arena(memory.bytes());
  EXPECT_GE(arena.capacity(), std::size_t{1} << 20);
  EXPECT_NE(arena.make_array<double>(1000).data(), nullptr);
}

#if defined(HFT_ARENA_ASAN)
// The arena tells AddressSanitizer which bytes it has handed out, so the asan
// preset catches the two bugs an arena makes easy.
TEST(BumpArenaDeathTest, AsanSeesAWritePastAnAllocation) {
  alignas(64) std::array<std::byte, 256> buffer{};
  BumpArena arena(buffer);
  auto *bytes = static_cast<volatile std::byte *>(arena.allocate(16, 16));
  EXPECT_DEATH(bytes[16] = std::byte{1}, "use-after-poison");
}

TEST(BumpArenaDeathTest, AsanSeesAUseAfterReset) {
  alignas(64) std::array<std::byte, 256> buffer{};
  BumpArena arena(buffer);
  auto *value = static_cast<volatile std::uint64_t *>(
      static_cast<void *>(arena.make<std::uint64_t>(1u)));
  arena.reset();
  EXPECT_DEATH(*value = 2, "use-after-poison");
}
#endif

// ---- ObjectPool ------------------------------------------------------------

struct Tracked {
  static inline int alive = 0;
  std::string name;
  explicit Tracked(std::string n) : name(std::move(n)) { ++alive; }
  ~Tracked() { --alive; }
};

TEST(ObjectPool, CreatesUntilFullThenRefuses) {
  ObjectPool<std::uint64_t> pool(3);
  EXPECT_NE(pool.create(1u), nullptr);
  EXPECT_NE(pool.create(2u), nullptr);
  EXPECT_NE(pool.create(3u), nullptr);
  EXPECT_TRUE(pool.full());
  EXPECT_EQ(pool.create(4u), nullptr);
  EXPECT_EQ(pool.size(), 3u);
}

TEST(ObjectPool, ReusesFreedSlotsAndKeepsOthersInPlace) {
  ObjectPool<std::uint64_t> pool(4);
  std::uint64_t *a = pool.create(1u);
  std::uint64_t *b = pool.create(2u);
  std::uint64_t *c = pool.create(3u);
  const auto b_index = pool.index_of(b);
  pool.destroy(b);
  EXPECT_EQ(pool.create(9u), b); // the freed slot comes back first
  EXPECT_EQ(pool.index_of(b), b_index);
  EXPECT_EQ(*a, 1u); // nobody else moved
  EXPECT_EQ(*c, 3u);
  EXPECT_EQ(pool[pool.index_of(c)], 3u);
}

TEST(ObjectPool, RunsDestructorsForObjectsStillAlive) {
  {
    ObjectPool<Tracked> pool(8);
    Tracked *a = pool.create("a");
    ASSERT_NE(pool.create("b"), nullptr);
    pool.destroy(a);
    EXPECT_EQ(Tracked::alive, 1);
  }
  EXPECT_EQ(Tracked::alive, 0);
}

TEST(ObjectPool, RejectsAZeroCapacity) {
  EXPECT_THROW(ObjectPool<int>{0}, std::invalid_argument);
}

// ---- IdIndex ---------------------------------------------------------------

TEST(IdIndex, FindsWhatWasInserted) {
  IdIndex index(100);
  EXPECT_GE(index.table_size(), 200u);
  EXPECT_TRUE(index.insert(42, 7));
  EXPECT_EQ(index.find(42), 7u);
  EXPECT_EQ(index.find(43), IdIndex::kNone);
}

TEST(IdIndex, RejectsDuplicatesAndOverflow) {
  IdIndex index(2);
  EXPECT_TRUE(index.insert(1, 10));
  EXPECT_FALSE(index.insert(1, 11)); // duplicate id
  EXPECT_EQ(index.find(1), 10u);
  EXPECT_TRUE(index.insert(2, 20));
  EXPECT_FALSE(index.insert(3, 30)); // max_entries reached
  EXPECT_EQ(index.size(), 2u);
}

// Thousands of random inserts and erases on a small, crowded table, checked
// against std::unordered_map after every step: this is what exercises the
// backward-shift deletion on long collision runs and on wrap-around.
TEST(IdIndex, AgreesWithUnorderedMapUnderRandomInsertsAndErases) {
  IdIndex index(64);
  std::unordered_map<std::uint64_t, IdIndex::Value> reference;
  std::mt19937_64 rng(2026);
  std::uniform_int_distribution<std::uint64_t> key(
      0, 199); // few keys: many collisions
  for (std::uint32_t step = 0; step < 50'000; ++step) {
    const std::uint64_t k = key(rng);
    if (rng() % 2 == 0) {
      const bool expected = reference.size() < 64 && !reference.contains(k);
      ASSERT_EQ(index.insert(k, step), expected) << "step " << step;
      if (expected)
        reference[k] = step;
    } else {
      ASSERT_EQ(index.erase(k), reference.erase(k) == 1) << "step " << step;
    }
    ASSERT_EQ(index.size(), reference.size());
    if (step % 64 == 0) {
      for (std::uint64_t probe = 0; probe < 200; ++probe) {
        const auto it = reference.find(probe);
        ASSERT_EQ(index.find(probe),
                  it == reference.end() ? IdIndex::kNone : it->second)
            << "key " << probe << " at step " << step;
      }
    }
  }
}

// ---- OrderStore ------------------------------------------------------------

Order order(std::uint64_t id, std::int64_t price = 100,
            std::uint32_t qty = 10) {
  Order o;
  o.id = id;
  o.price = price;
  o.quantity = qty;
  return o;
}

TEST(OrderStore, InsertsFindsAndErasesById) {
  OrderStore store(10);
  const auto inserted = store.insert(order(1001, 250, 5));
  ASSERT_TRUE(inserted.ok());
  const auto h = store.find(1001);
  ASSERT_EQ(h, inserted.handle);
  EXPECT_EQ(store[h].price, 250);
  EXPECT_EQ(store[h].quantity, 5u);
  EXPECT_TRUE(store.erase(1001));
  EXPECT_EQ(store.find(1001), OrderStore::kNoOrder);
  EXPECT_FALSE(store.erase(1001));
}

TEST(OrderStore, RejectsWhenFullAndCountsIt) {
  OrderStore store(3);
  for (std::uint64_t id = 1; id <= 3; ++id) {
    ASSERT_TRUE(store.insert(order(id)).ok());
  }
  const auto refused = store.insert(order(4));
  EXPECT_EQ(refused.status, OrderStore::Status::full);
  EXPECT_EQ(store.rejected_full(), 1u);
  ASSERT_TRUE(store.erase(2));
  EXPECT_TRUE(store.insert(order(4)).ok()); // a cancel makes room again
}

TEST(OrderStore, RejectsADuplicateId) {
  OrderStore store(4);
  ASSERT_TRUE(store.insert(order(7, 100)).ok());
  const auto again = store.insert(order(7, 101));
  EXPECT_EQ(again.status, OrderStore::Status::duplicate_id);
  EXPECT_EQ(store.rejected_duplicate(), 1u);
  EXPECT_EQ(store[store.find(7)].price, 100); // the original is untouched
}

TEST(OrderStore, HandlesStayValidWhileOtherOrdersComeAndGo) {
  OrderStore store(1000);
  const auto keep = store.insert(order(500, 42)).handle;
  for (std::uint64_t id = 1; id < 400; ++id) {
    ASSERT_TRUE(store.insert(order(id)).ok());
  }
  for (std::uint64_t id = 1; id < 400; id += 2) {
    ASSERT_TRUE(store.erase(id));
  }
  EXPECT_EQ(store.find(500), keep);
  EXPECT_EQ(store[keep].price, 42);
  EXPECT_EQ(store.size(), 1u + 199u);
}

} // namespace
