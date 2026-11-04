#pragma once

// SpscRing: a bounded, lock-free queue between exactly one producer thread
// and exactly one consumer thread.
//
// The workhorse of the stack's hot path: the feed handler hands decoded
// market data to the strategy through one, and every stage after it does
// the same. No locks, no system calls, no allocation after construction.
//
// How it stays fast and correct:
//   - Two counters. The producer alone writes tail_, the consumer alone
//     writes head_. They only ever increase; a slot is counter % Capacity,
//     so all Capacity slots are usable and "full" is tail - head == Capacity.
//   - Release/acquire pairs. The producer constructs the element, then
//     publishes it with a release store to tail_; the consumer's acquire
//     load of tail_ guarantees it sees the finished element. Symmetrically
//     for head_ when a slot is handed back.
//   - No false sharing. tail_ and head_ live kNoFalseSharing bytes apart,
//     so each counter's cache line is written by one core only.
//   - Cached counters. Each side keeps a private copy of the other side's
//     counter and reloads it only when the ring looks full (producer) or
//     empty (consumer), so in the common case neither side touches the other
//     side's cache line at all.
//
// Thread rules:
//  - try_push()/try_emplace() from one producer thread;
//  - front()/pop()/try_pop() from one consumer thread. Anything else is a data
//    race.

#include <atomic>
#include <cassert>
#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

#include "hft/core/cache_line.hpp"

namespace hft::core {

template <class T, std::size_t Capacity> class SpscRing {
  static_assert(
      Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
      "SpscRing capacity must be a power of two, so a slot index is a mask");
  static_assert(std::is_nothrow_destructible_v<T>,
                "elements are destroyed on the hot path");

public:
  SpscRing() = default;
  SpscRing(const SpscRing &) = delete;
  SpscRing &operator=(const SpscRing &) = delete;

  // Destroys the elements still in the ring. Not thread safe.
  ~SpscRing() {
    while (front() != nullptr) {
      pop();
    }
  }

  [[nodiscard]] static constexpr std::size_t capacity() noexcept {
    return Capacity;
  }

  // producer thread
  template <class... Args>
  bool try_emplace(Args &&...args) noexcept(
      std::is_nothrow_constructible_v<T, Args...>) {
    // only we write it
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    if (tail - head_cached_ == Capacity) {
      // the consumer may have freed slots
      head_cached_ = head_.load(std::memory_order_acquire);
      if (tail - head_cached_ == Capacity) {
        return false;
      }
    }
    ::new (static_cast<void *>(slots_[tail & kMask].bytes))
        T(std::forward<Args>(args)...);
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }

  bool
  try_push(const T &value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
    return try_emplace(value);
  }

  bool try_push(T &&value) noexcept(std::is_nothrow_move_constructible_v<T>) {
    return try_emplace(std::move(value));
  }

  // consumer thread
  // The oldest element, or nullptr when the ring is empty. It stays in the
  // ring, untouched by the producer, until pop(): read it in place.
  [[nodiscard]] T *front() noexcept {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    if (head == tail_cache_) {
      tail_cache_ = tail_.load(std::memory_order_acquire);
      if (head == tail_cache_) {
        return nullptr;
      }
    }
    return element(head);
  }

  // Destroys the front element and hands its slot back to the producer.
  // Precondition: front() returned an element since the last pop().
  void pop() noexcept {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    assert(head != tail_cache_ &&
           "SpscRing::pop() needs an element: check front() first");
    element(head)->~T();
    // The slot is free once we are done with it
    head_.store(head + 1, std::memory_order_release);
  }

  // Moves the front element into `out`. Returns false when the ring is empty.
  bool try_pop(T &out) noexcept(std::is_nothrow_move_assignable_v<T>) {
    T *value = front();
    if (value == nullptr) {
      return false;
    }
    out = std::move(*value);
    pop();
    return true;
  }

  // Both producer and consumer thread can use
  [[nodiscard]] std::size_t size_approx() const noexcept {
    const std::size_t head = head_.load(std::memory_order_acquire);
    const std::size_t tail = tail_.load(std::memory_order_acquire);
    return tail - head;
  }

private:
  static constexpr std::size_t kMask = Capacity - 1;

  struct Slot {
    alignas(T) std::byte bytes[sizeof(T)];
  };

  // Producer's cache line: (to ensure no false sharing)
  // What it writes on every push, and its copy of head_.
  alignas(kNoFalseSharing) std::atomic<std::size_t> tail_{0};
  std::size_t head_cached_ = 0;

  // Consumer;s cache line:
  alignas(kNoFalseSharing) std::atomic<std::size_t> head_{0};
  std::size_t tail_cache_ = 0;

  // The elements, starting on a line of their own
  alignas(kNoFalseSharing) Slot slots_[Capacity];

  T *element(std::size_t index) noexcept {
    return std::launder(
        static_cast<T *>(static_cast<void *>(slots_[index & kMask].bytes)));
  }
};
} // namespace hft::core
