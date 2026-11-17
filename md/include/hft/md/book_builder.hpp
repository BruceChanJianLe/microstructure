#pragma once

// BookBuilder: ITCH order messages in, books and best-price changes out.
//
// It follows every order of the instruments it was asked for. An Add Order
// puts the order in a core::OrderStore, by its reference number, and its
// shares on its price level; executions and cancels take shares off; a Delete
// takes the rest; a Replace is a plus an Add under a new reference
// that keeps the side and loses the time priority. instruments are named by
// symbol: the day's Stock Directory messages say which locate each one has,
// and messages for other locates are ignored after one array lookup.
//
// apply() takes one message and reports whether the best bid or offer of its
// book changed. A Replace is judged after both of its halves, so it never
// reports a quote that never existed. Messages that contradict the book (an
// order the builder never saw, more shares executed than it has) are counted
// in the stats, never thrown: after an unrecoverd gap they are expected, and
// the book is no longer trustworthy until it is rebuilt.
//
// Single-threaded, and nothing allocates after construction.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "hft/core/order_store.hpp"
#include "hft/md/book.hpp"
#include "hft/md/itch.hpp"

namespace hft::md {

// A book's new best bid and offer, and the message that made it
struct BboUpdate {
  std::uint16_t locate = 0;
  // MoldUDP64 nbumber of the message
  std::uint64_t sequence = 0;
  // ITCH: ns since midnight
  std::uint64_t timestamp = 0;
  Bbo bbo;
};

struct BuilderStats {
  // passed to apply()
  std::uint64_t messages = 0;
  // messages that changed a followed book
  std::uint64_t book_changes = 0;
  // ... and its best bid or offer
  std::uint64_t bbo_changes = 0;
  // unknown type or wrong length
  std::uint64_t malformed = 0;
  // an execution, cancel, delete or replace of no known order
  std::uint64_t unknown_order = 0;
  // more shares executed or cancelled than the order had
  std::uint64_t over_execution = 0;
  // an Add with a reference that is already live
  std::uint64_t duplicate_order = 0;
  // no room for another order
  std::uint64_t store_full = 0;
  // no room for another price level
  std::uint64_t book_full = 0;
  // a message naming an order of another instrument
  std::uint64_t wrong_instrument = 0;
  // a level that disagrees with its orders
  std::uint64_t book_mismatch = 0;
  // changes after which the best bid is at or above the best ask
  std::uint64_t crossed = 0;
};

class BookBuilder {
public:
  // price levels per side
  static constexpr std::size_t kDepth = 256;
  using BookType = Book<kDepth>;

  struct Config {
    // instruments to follow
    std::vector<std::string> symbols;
    // live orders across them
    std::size_t max_orders = 1 << 20;
  };

  explicit BookBuilder(Config config);
  ~BookBuilder();
  BookBuilder(const BookBuilder &) = delete;
  BookBuilder &operator=(const BookBuilder &) = delete;

  // Follows `symbol` (one of the configured ones) at `locate` without waiting
  // for its Stock Directory message. False for a symbol that is not configured.
  bool subscribe(std::uint16_t locate, std::string_view symbol);

  // Applies one ITCH message, numbered `sequence` by its MoldUDP64 packet.
  // True, with `out` filled in, when its book's best bid or offer changed.
  bool apply(std::span<const std::byte> message, std::uint64_t sequence,
             BboUpdate &out) noexcept;

  // The book at `locate`, or nullptr when that locate is not followed.
  [[nodiscard]] const BookType *book(std::uint16_t locate) const noexcept;

  // The locate a configured symbol was given today, or 0 if not yet known.
  [[nodiscard]] std::uint16_t locate_of(std::string_view symbol) const noexcept;

  // Forgets every order and level, keeping the subscriptions: for a rebuild.
  void clear() noexcept;

  [[nodiscard]] const BuilderStats &stats() const noexcept { return stats_; }

  [[nodiscard]] std::size_t live_orders() const noexcept {
    return orders_.size();
  }

private:
  struct Handler;
  struct Followed;

  Followed *followed(std::uint16_t locate) noexcept;

  // configured, in order
  std::vector<itch::Symbol> symbols_;
  // one per configured symbol, created up front
  std::vector<std::unique_ptr<Followed>> books_;
  // locate -> 1 + index into books_, 0: not followed
  std::vector<std::uint16_t> slot_of_locate_;
  core::OrderStore orders_;
  BuilderStats stats_;
};

} // namespace hft::md
