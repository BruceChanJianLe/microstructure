#pragma once

// BumpArena: allocation by moving a pointer forward.

// Allocating is an alignment round-up, a bounds check and an addition: no
// lock, no system call, no search for a free block. Nothing is freed one
// object at a time; reset() release everything at once. That fits work
// with a clear end, such as one message's scratch space or one trading
// session's reference data, and it never touches the general-purpose heap.

// The arena does not own its memory: give it a buffer, typically from a
// HugePageBuffer, so every byte is faulted in and locked
// before the first allocation. When the buffer is used up, allocate()
// returns nullptr: it never falls back to malloc behind your back.

// Below are notes for debugging: (method poison and unpoison)
// To AddressSanitizer the whole buffer is one block, so on its own it cannot
// see a write that runs from one arena object to the next, or a use after
// reset(). In the asan preset the arena therefore marks ("poisons") every
// byte it has not handed out, and posons every again on reset().

// Single-threaded: one arena per thread.

#include <cstddef>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <utility>

#if defined(__SANITIZE_ADDRESS__) // GCC
#define HFT_ARENA_ASAN 1
#elif defined(__has_feature) // Clang
#if __has_feature(address_sanitizer)
#define HFT_ARENA_ASAN 1
#endif
#endif
#if defined(HFT_ARENA_ASAN)
#include <sanitizer/asan_interface.h>
#endif

namespace hft::core {

class BumpArena {
public:
  explicit BumpArena(std::span<std::byte> buffer) noexcept
      : begin_(buffer.data()), next_(buffer.data()), capacity_(buffer.size()) {
    poison(begin_, capacity_);
  }
  BumpArena(const BumpArena &) = delete;
  BumpArena &operator=(const BumpArena &) = delete;
  ~BumpArena() {
    // the buffer's owner may reuse it
    unpoison(begin_, capacity_);
  }

  // \return bytes aligned to `alignment` (a power of two)
  // or nullptr if they do not fit in what is left
  [[nodiscard]] void *
  allocate(std::size_t bytes,
           std::size_t alignment = alignof(std::max_align_t)) noexcept {
    void *p = next_;
    std::size_t space = remaining();

    // std::align rounds p up and checks both the padding and the size
    // against space, with no arithemtic that could overflow.
    if (std::align(alignment, bytes, p, space) == nullptr) {
      return nullptr;
    }
    next_ = static_cast<std::byte *>(p) + bytes;
    unpoison(p, bytes);
    return p;
  }

  // Constructs a T in the arena;
  // \return a nullptr when it does not fit.
  // \attention The arena never runs destructors, so T must not need one.
  template <class T, class... Args> [[nodiscard]] T *make(Args &&...args) {
    static_assert(std::is_trivially_destructible_v<T>,
                  "BumpArena never runs destructors (make): store trivially "
                  "destructible types");
    void *p = allocate(sizeof(T), alignof(T));
    return p == nullptr ? nullptr : ::new (p) T(std::forward<Args>(args)...);
  }

  // `count` value-initialized Ts;
  // \return an empty span when they do not fit.
  template <class T> [[nodiscard]] std::span<T> make_array(std::size_t count) {
    static_assert(std::is_trivially_destructible_v<T>,
                  "BumpArena never runs destructors (make_array): store "
                  "trivially destructible types");
    if (count > capacity_ / sizeof(T))
      return {};

    void *p = allocate(count * sizeof(T), alignof(T));
    if (p == nullptr)
      return {};
    T *first = static_cast<T *>(p);
    for (std::size_t i = 0; i < count; ++i) {
      ::new (static_cast<void *>(first + i)) T();
    }
    return {first, count};
  }

  // Releases everything allocated so far. Pointers into the arena dangle.
  void reset() noexcept {
    next_ = begin_;
    poison(begin_, capacity_);
  }

  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
  [[nodiscard]] std::size_t used() const noexcept {
    return static_cast<std::size_t>(next_ - begin_);
  }
  // Bytes left after the last allocation. An allocation with a stricter
  // alignment may also need some of them for padding.
  [[nodiscard]] std::size_t remaining() const noexcept {
    return capacity_ - used();
  }

private:
#if defined(HFT_ARENA_ASAN)
  static void poison(void *p, std::size_t n) noexcept {
    __asan_poison_memory_region(p, n);
  }
  static void unpoison(void *p, std::size_t n) noexcept {
    __asan_unpoison_memory_region(p, n);
  }
#else
  static void poison(void *, std::size_t) noexcept {}
  static void unpoison(void *, std::size_t) noexcept {}
#endif

  std::byte *begin_;
  std::byte *next_;
  std::size_t capacity_;
};

} // namespace hft::core
