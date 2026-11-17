#pragma once

// ObjectPool: a fixed number of slots for objects taht come and go

// The matching engine creates and cancels orders all day; a pool
// gives each one a slot in memory reserved once, at start-up, in a
// HugePageBuffer: faulted in, locked, and never returned.
// Creating takes the first free slot from a free list and destroying puts
// it back: both O(1), no allocator call, and no other object moves. When
// every slow is in use, crate() returns nullptr, so running out is an
// explicit decision (reject the order), not a surprise allocation in the
// middle of the trading day.

// Each slot has a stable 32-bit index, a compact handle that other
// structures (the order-id index, a price level's queue) store instead of
// a pointer.

// Single-threaded: one thread owns a pool

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <hft/common/hugepages.hpp>

namespace hft::core {

template <class T> class ObjectPool {
public:
  using Index = std::uint32_t;
  static constexpr Index kNone = std::numeric_limits<Index>::max();

  explicit ObjectPool(std::size_t capacity)
      : capacity_(checked(capacity)),
        memory_(HugePageBuffer::allocate(slots_bytes(capacity_) +
                                         capacity_ * sizeof(Index))) {
    for (Index i = 0; i < capacity_; ++i) {
      next()[i] = (i + 1) < capacity_ ? (i + 1) : kNone;
    }
  }
  ObjectPool(const ObjectPool &) = delete;
  ObjectPool &operator=(const ObjectPool &) = delete;
  ~ObjectPool() {
    if constexpr (!std::is_trivially_destructible_v<T>) {
      for (Index i = 0; i < capacity_; ++i) {
        if (next()[i] == kLive) {
          slot(i)->~T();
        }
      }
    }
  }

  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool full() const noexcept { return free_head_ == kNone; }
  [[nodiscard]] const HugePageBuffer &memory() const noexcept {
    return memory_;
  }

  // Constructs  a T in a free slot;
  // \return nullptr when every slot is in used.
  template <class... Args>
  [[nodiscard]] T *
  create(Args &&...args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
    const Index i = free_head_;
    if (i == kNone) {
      return nullptr;
    }
    T *object = ::new (static_cast<void *>(slot_bytes(i)))
        T(std::forward<Args>(args)...);
    // after construction: if throws, the slot stays free
    free_head_ = next()[i];
    next()[i] = kLive;
    ++size_;
    return object;
  }

  // Destroys an object from this pool and fress its slot.
  void destroy(T *object) noexcept { destroy(index_of(object)); }

  void destroy(Index i) noexcept {
    assert(i < capacity_ && next()[i] == kLive &&
           "ObjectPool::destroy() of a slot that is not in use");
    slot(i)->~T();
    next()[i] = free_head_;
    free_head_ = i;
    --size_;
  }

  void clear() noexcept {
    for (Index i = 0; i < capacity_; ++i) {
      if constexpr (!std::is_trivially_destructible_v<T>) {
        if (next()[i] == kLive) {
          slot(i)->~T();
        }
      }
      next()[i] = ((i + 1) < capacity_) ? (i + 1) : kNone;
    }
    free_head_ = 0;
    size_ = 0;
  }

  [[nodiscard]] Index index_of(const T *object) const noexcept {
    const auto offset = static_cast<std::size_t>(
        static_cast<const std::byte *>(static_cast<const void *>(object)) -
        memory_.bytes().data());
    assert(offset < capacity_ * sizeof(T) && offset % sizeof(T) == 0 &&
           "not an object from this pool");
    return static_cast<Index>(offset / sizeof(T));
  }

  [[nodiscard]] T &operator[](Index i) noexcept {
    assert(i < capacity_ && next()[i] == kLive &&
           "ObjectPool slot is not in use");
    return *slot(i);
  }

  [[nodiscard]] const T &operator[](Index i) const noexcept {
    assert(i < capacity_ && next()[i] == kLive &&
           "ObjectPool slot is not in use");
    return *std::launder(static_cast<const T *>(
        static_cast<const void *>(memory_.bytes().data() + i * sizeof(T))));
  }

private:
  // in next(): this slot holds an object
  static constexpr Index kLive = kNone - 1;

  static Index checked(std::size_t capcity) {
    if (capcity == 0 || capcity >= kLive) {
      throw std::invalid_argument(
          "ObjectPool capacity must be between 1 and 2^32 - 2");
    }
    return static_cast<Index>(capcity);
  }

  // Slots first (the buffer is 2MiB aligned, so they are aligned for T),
  // then the free list, aligned for Index
  static std::size_t slots_bytes(std::size_t capacity) noexcept {
    const std::size_t bytes = capacity * sizeof(T);
    return (bytes + alignof(Index) - 1) / alignof(Index) * alignof(Index);
  }

  std::byte *slot_bytes(Index i) noexcept {
    return memory_.bytes().data() + std::size_t{i} * sizeof(T);
  }

  T *slot(Index i) noexcept {
    return std::launder(static_cast<T *>(static_cast<void *>(slot_bytes(i))));
  }

  Index *next() const noexcept {
    return static_cast<Index *>(
        static_cast<void *>(memory_.bytes().data() + slots_bytes(capacity_)));
  }

  Index capacity_;
  HugePageBuffer memory_;
  Index free_head_ = 0;
  std::size_t size_ = 0;
};
} // namespace hft::core
