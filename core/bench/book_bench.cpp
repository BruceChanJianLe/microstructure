// What a book does all day, on two layouts, and parsing in place.

// Levels/Update/<layout>/<depth>:
// find the level at a dpeth, change its quantity

// Levels/InsertErase/<layouts>/<depth>:
// Add a level at a depth, then remove it

// Parse/TlvMessages:
// walk a 64 KiB buffer of small messages

// <layouts> is hft::core::PriceLevels (prices in their own array, one 16-byte
// record per level) or AosLevels below: the same algorithm on one array of
// 24-byte {price, quantity, count, first order} structs, the obvious layout.

#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "hft/common/cpu.hpp"
#include "hft/core/byte_reader.hpp"
#include "hft/core/price_levels.hpp"

namespace {

using hft::core::Side;

template <std::size_t Capacity> class AosLevels {
public:
  struct Level {
    std::int64_t price;
    std::uint64_t quantity;
    std::uint32_t order_count;
    std::uint32_t first_order;
  };
  static constexpr std::size_t npos = std::numeric_limits<std::size_t>::max();

  std::size_t find_or_insert(std::int64_t price) {
    const std::size_t i = position(price);
    if (i < size_ && levels_[i].price == price) {
      return i;
    }
    if (size_ == Capacity) {
      return npos;
    }
    std::copy_backward(levels_.begin() + static_cast<std::ptrdiff_t>(i),
                       levels_.begin() + static_cast<std::ptrdiff_t>(size_),
                       levels_.begin() +
                           static_cast<std::ptrdiff_t>(size_ + 1));
    levels_[i] = Level{price, 0, 0, 0};
    ++size_;
    return i;
  }

  std::size_t find(std::int64_t price) const {
    const std::size_t i = position(price);
    return i < size_ && levels_[i].price == price ? i : npos;
  }

  void erase_at(std::size_t i) {
    std::copy(levels_.begin() + static_cast<std::ptrdiff_t>(i + 1),
              levels_.begin() + static_cast<std::ptrdiff_t>(size_),
              levels_.begin() + static_cast<std::ptrdiff_t>(i));
    --size_;
  }

  Level &level(std::size_t i) { return levels_[i]; }

  std::size_t size() const { return size_; }

private:
  // bids: highest first; same search as PriceLevels
  std::size_t position(std::int64_t price) const {
    const std::size_t head = std::min<std::size_t>(size_, 8);
    for (std::size_t i = 0; i < head; ++i) {
      if (levels_[i].price <= price) {
        return i;
      }
    }
    return static_cast<std::size_t>(
        std::partition_point(
            levels_.begin() + static_cast<std::ptrdiff_t>(head),
            levels_.begin() + static_cast<std::ptrdiff_t>(size_),
            [price](const Level &l) { return l.price > price; }) -
        levels_.begin());
  }

  std::array<Level, Capacity> levels_{};
  std::size_t size_ = 0;
};

using Split = hft::core::PriceLevels<Side::buy, 1024>;
using Aos = AosLevels<1024>; // Array of structs

constexpr std::int64_t kTop = 1'000'000; // best bid, in ticks
constexpr std::size_t kLevels = 512;     // levels in the book

void pin_to_a_performance_core() {
  const std::vector<int> cpus = hft::performance_cpus();
  if (cpus.size() > 1) {
    (void)hft::pin_current_thread(cpus[1]);
  }
}

template <class Book> std::unique_ptr<Book> make_book() {
  pin_to_a_performance_core();
  auto book = std::make_unique<Book>();
  // Every other tick, so a level can be inserted between two existing ones.
  for (std::size_t i = 0; i < kLevels; ++i) {
    (void)book->find_or_insert(kTop - 2 * static_cast<std::int64_t>(i));
  }
  return book;
}

template <class Book> void BM_Update(benchmark::State &state) {
  auto book = make_book<Book>();
  const std::int64_t price = kTop - 2 * state.range(0);
  for (auto _ : state) {
    const std::size_t i = book->find(price);
    book->level(i).quantity += 1;
    benchmark::DoNotOptimize(book->level(i));
  }
}

template <class Book> void BM_InsertErase(benchmark::State &state) {
  auto book = make_book<Book>();
  // Between 2 levels
  const std::int64_t price = kTop - 2 * state.range(0) + 1;
  for (auto _ : state) {
    std::size_t i = book->find_or_insert(price);
    benchmark::DoNotOptimize(i);
    book->erase_at(i);
  }
}

BENCHMARK(BM_Update<Split>)
    ->Name("Levels/Update/PriceLevels")
    ->Arg(0)
    ->Arg(4)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256);
BENCHMARK(BM_Update<Aos>)
    ->Name("Levels/Update/AosLevels")
    ->Arg(0)
    ->Arg(4)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256);
BENCHMARK(BM_InsertErase<Split>)
    ->Name("Levels/InsertErase/PriceLevels")
    ->Arg(0)
    ->Arg(4)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256);
BENCHMARK(BM_InsertErase<Aos>)
    ->Name("Levels/InsertErase/AosLevels")
    ->Arg(0)
    ->Arg(4)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256);

// Type-length-Value
void BM_ParseTlv(benchmark::State &state) {
  std::vector<std::byte> buffer;
  for (std::size_t n = 0; buffer.size() < 64 * 1024 - 64; ++n) {
    const std::size_t length = 4 + (n * 7) % 37;
    buffer.push_back(std::byte{static_cast<std::uint8_t>(n % 5)});
    buffer.push_back(std::byte{static_cast<std::uint8_t>(length)});
    buffer.push_back(std::byte{0});
    buffer.resize(buffer.size() + length, std::byte{0x2A});
  }

  std::size_t message = 0;
  for (auto _ : state) {
    hft::core::ByteReader r(buffer);
    std::uint64_t sum = 0;
    message = 0;
    for (;;) {
      const std::uint8_t type = r.u8();
      const auto payload = r.bytes(r.le16());
      if (r.failed()) {
        break;
      }
      sum += type + payload.size();
      ++message;
    }
    benchmark::DoNotOptimize(sum);
  }
  state.SetBytesProcessed(state.iterations() *
                          static_cast<std::int64_t>(buffer.size()));
  state.counters["message"] = static_cast<double>(message);
}

BENCHMARK(BM_ParseTlv)->Name("Parse/TlvMessages");
} // namespace
