#pragma once

// OrderStore: every live order, in memory reserved at start-up.

// Done for the matching engine: a fixed capacity
// chosen when the egine starts, and an explicit rejection when it is full.
// Orders live in an ObjectPool (O(1) insert and erase, no order ever moves)
// and an IdIndex finds them by id in O(1). A duplicate id is rejected at
// insert: two live orders with one id is a protocol error, not something to
// tolerate.

// Single-threaded: the engine thread owns the store.

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "hft/core/id_index.hpp"
#include "hft/core/object_pool.hpp"
#include "hft/core/side.hpp"

namespace hft::core {

// One resting order. 32 bytes, so two share a cache line, and trivially
// copyable, so it can be stored, copied and journaled as plain bytes.
struct Order {
  std::uint64_t id = 0;
  // in ticks: integers, never floating point
  std::int64_t price = 0;
  std::uint32_t quantity = 0;
  std::uint32_t next = 0;
  std::uint32_t prev = 0;
  Side side = Side::buy;
  std::uint8_t flags = 0;
  // stock locate; fits in the 2 padding bytes
  std::uint16_t instrument = 0;
};

static_assert(sizeof(Order) == 32, "two orders per 64-byte cache line");
static_assert(std::is_trivially_copyable_v<Order>);

class OrderStore {
public:
  using Handle = ObjectPool<Order>::Index;
  static constexpr Handle kNoOrder = ObjectPool<Order>::kNone;

  enum class Status : std::uint8_t { ok, full, duplicate_id };

  struct Insertion {
    Handle handle = kNoOrder;
    Status status = Status::ok;
    [[nodiscard]] bool ok() const noexcept { return status == Status::ok; }
  };

  // Reserves memory for `capacity` live orders, and an id index twice that size
  explicit OrderStore(std::size_t capacity)
      : pool_(capacity), index_(capacity) {}

  [[nodiscard]] Insertion insert(const Order &order) noexcept {
    if (pool_.full()) {
      ++rejected_full_;
      return {kNoOrder, Status::full};
    }

    if (index_.find(order.id) != IdIndex::kNone) {
      ++rejected_duplicate_;
      return {kNoOrder, Status::duplicate_id};
    }

    Order *stored = pool_.create(order);
    const Handle handle = pool_.index_of(stored);
    // cannot fail: the id is new and the index has room
    index_.insert(order.id, handle);
    return {handle, Status::ok};
  }

  // The order with this id, or kNoOrder
  [[nodiscard]] Handle find(std::uint64_t id) const noexcept {
    return index_.find(id);
  }

  [[nodiscard]] Order &operator[](Handle h) noexcept { return pool_[h]; }
  [[nodiscard]] const Order &operator[](Handle h) const noexcept {
    return pool_[h];
  }

  bool erase(std::uint64_t id) noexcept {
    const Handle h = index_.find(id);
    if (h == kNoOrder) {
      return false;
    }
    index_.erase(id);
    pool_.destroy(h);
    return true;
  }

  void clear() noexcept {
    pool_.clear();
    index_.clear();
  }

  [[nodiscard]] std::size_t size() const noexcept { return pool_.size(); }
  [[nodiscard]] std::size_t capacity() const noexcept {
    return pool_.capacity();
  }
  [[nodiscard]] std::uint64_t rejected_full() const noexcept {
    return rejected_full_;
  }
  [[nodiscard]] std::uint64_t rejected_duplicate() const noexcept {
    return rejected_duplicate_;
  }

private:
  ObjectPool<Order> pool_;
  IdIndex index_;
  std::uint64_t rejected_full_ = 0;
  std::uint64_t rejected_duplicate_ = 0;
};

} // namespace hft::core
