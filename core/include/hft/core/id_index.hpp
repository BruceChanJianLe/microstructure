#pragma once

// IdIndex: order id -> pool slot, in one table allocated at start-up

// Every modify, cancel and fill names an order by its id, so finding it must
// not scan. This is an open-addressing hash table: one flat arraya of
// entries, a multiplicative hash picks where a key starts looking, and
// collisions take the next free entry (linear probing), which keeps a
// lookup inside one or two cache lines. The table is at least twice the
// number of ids it may hold, so probes stay short.

// Removal shifts later entries of the same probe run back into the gap
// ("backward-shift deletion") instead of leaving a tombstone. Tombstones
// make loopups slower as a day of inserts and cancels goes by; with backward
// shift the table is as fast at 4pm as at 9pm

// Single-threaded: one thread owns an index

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include <hft/common/hugepages.hpp>

namespace hft::core {

class IdIndex {
public:
  using Value = std::uint32_t;
  static constexpr Value kNone = std::numeric_limits<Value>::max();

  explicit IdIndex(std::size_t max_entries)
      : max_entries_(checked(max_entries)),
        mask_(std::bit_ceil(2 * max_entries) - 1),
        shift_(static_cast<unsigned>(64 - std::countr_zero(mask_ + 1))),
        memory_(HugePageBuffer::allocate((mask_ + 1) * sizeof(Entry))) {
    for (std::size_t i = 0; i <= mask_; ++i) {
      ::new (static_cast<void *>(entries() + i)) Entry{};
    }
  }
  IdIndex(const IdIndex &) = delete;
  IdIndex &operator=(const IdIndex &) = delete;

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] std::size_t max_entries() const noexcept {
    return max_entries_;
  }

  // Removes every id, in O(table size): for starting over, not for the hot path
  void clear() noexcept {
    for (std::size_t i = 0; i <= mask_; ++i) {
      entries()[i] = Entry{};
    }
    size_ = 0;
  }

  [[nodiscard]] std::size_t table_size() const noexcept { return mask_ + 1; }

  // Adds key -> value.
  // \return false, changes nothing, when the key is already present or
  // max_entries ids are stored.
  // \attention value must not be kNone.
  bool insert(std::uint64_t key, Value value) noexcept {
    if (size_ == max_entries_) {
      return false;
    }
    std::size_t i = home(key);
    for (;; i = (i + 1) & mask_) {
      Entry &e = entries()[i];
      if (e.value == kNone)
        break;
      if (e.key == key)
        return false;
    }
    entries()[i] = Entry{key, value, 0};
    ++size_;
    return true;
  }

  // The value stored for `key`, of KNone
  [[nodiscard]] Value find(std::uint64_t key) const noexcept {
    for (std::size_t i = home(key);; i = (i + 1) & mask_) {
      const Entry &e = entries()[i];
      if (e.value == kNone)
        return kNone;
      if (e.key == key)
        return e.value;
    }
  }

  bool erase(std::uint64_t key) noexcept {
    std::size_t i = home(key);
    for (;; i = (i + 1) & mask_) {
      const Entry &e = entries()[i];
      if (e.value == kNone)
        return false;
      if (e.key == key)
        break;
    }

    // Close the gap at i: move back every later entry of the run that would
    // otherwise become unreachable from its home slot.
    for (std::size_t j = i;;) {
      j = (j + 1) & mask_;
      const Entry &e = entries()[j];
      if (e.value == kNone)
        break;
      const std::size_t h = home(e.key);
      // Entry j may stay if its home lies cyclically in (i, j]
      const bool stays = i <= j ? (i < h && h <= j) : (i < h || h <= j);
      if (stays)
        continue;
      entries()[i] = e;
      i = j;
    }
    entries()[i] = Entry{};
    --size_;
    return true;
  }

private:
  struct Entry {
    std::uint64_t key = 0;
    Value value = kNone;
    std::uint32_t pad = 0;
  };
  static_assert(sizeof(Entry) == 16, "four entries per 64-byte cache line");

  static std::size_t checked(std::size_t max_entries) {
    if (max_entries == 0 || max_entries > (std::size_t{1} << 31)) {
      throw std::invalid_argument("");
    }
    return max_entries;
  }

  // Fibonacci hasing: multiply by 2^64 / golden ratio and keep the top
  // bits, which mixes sequential ids (the usual case) across the table
  [[nodiscard]] std::size_t home(std::uint64_t key) const noexcept {
    return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> shift_);
  }

  [[nodiscard]] Entry *entries() const noexcept {
    return static_cast<Entry *>(static_cast<void *>(memory_.bytes().data()));
  }

  std::size_t max_entries_;
  std::size_t mask_;
  unsigned shift_;
  HugePageBuffer memory_;
  std::size_t size_ = 0;
};

} // namespace hft::core
