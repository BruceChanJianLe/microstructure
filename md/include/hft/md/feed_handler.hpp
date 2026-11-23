#pragma once

// Feedhandler: what the market-data thread does with every datagram
//
// feed A --+                                          +--> SpscRing -->
// consumer 1 feed B --+--> Sequencer --> BookBuilder --> BBO ----+--> SpscRing
// --> consumer 2 R -------+    (order,       (books)                 +--> ...
//                gaps, A/B)
//
// The thread polls its PacketSources and hands each datagram to
// on_datagram(); everything after that is here. Each change of a book's best
// bid or offer becomes one 64-byte BboRecord, pushed into every consumer's
// ring. The thread never waits for a consumer: when a ring is full, the
// instrument is marked dirty for that consumer, and its current best bid and
// offer is pushed as soon as there is room (resync). A slow consumer may skip
// quotes in between, but it never ends up showing one that no longer exists.
//
// When the Sequencer declares messages lost, the books can no longer be
// trusted (the lost message could have been any instrument's): every record
// from then on carries kStale, and each book's current state is pushed again
// so consumers learn it at once. A new session starts the books afresh
//
// Like the Sequencer it has no I/O and no clock of its own, so it is tested
// with scripted datagram; nothing allocates after construction.

#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

#include "hft/core/spsc_ring.hpp"
#include "hft/md/book_builder.hpp"
#include "hft/md/sequencer.hpp"

namespace hft::md {

struct BboRecord {
  // the book may be wronte: msgs were lost
  static constexpr std::uint8_t kStale = 1;
  // a later push of the current state, after ring was full
  static constexpr std::uint8_t kResync = 2;

  std::uint16_t locate = 0;
  std::uint8_t flags = 0;
  // the last message applied when this was the state
  std::uint64_t sequence = 0;
  // that message's ITCH timestamp (ns since midnight, the publisher's clock)
  std::uint64_t timestamp = 0;
  // when its datagram reached on_datagram() (the caller's clock)
  std::int64_t received_ns = 0;
  std::int64_t bid_price = 0;
  // 0: no bid
  std::uint64_t bid_shares = 0;
  std::int64_t ask_price = 0;
  // 0: no ask
  std::uint64_t ask_shares = 0;
};

static_assert(sizeof(BboRecord) == 64, "one cache line per update");

using BboRing = core::SpscRing<BboRecord, 4096>;

struct FeedStats {
  std::uint64_t datagrams = 0;
  // pushed into rings, counting each ring
  std::uint64_t records = 0;
  // pushes that found a ring full (the instrument went dirty)
  std::uint64_t ring_full = 0;
  // current states pushed later
  std::uint64_t resyncs = 0;
};

class FeedHandler {
public:
  using RequestFn = std::function<void(
      const mold::Session &, std::uint64_t first, std::uint16_t count)>;

  struct Config {
    BookBuilder::Config books;
    SequencerConfig sequencer;
    // sends a MoldUDP64 re-request; empty: gaps are only waited out
    RequestFn request;
  };

  // `rings`: one per consumer, each with exactly one consumer thread.
  FeedHandler(Config config, std::span<BboRing *const> rings);

  // One datagram from feed A, B or the re-request server, received at `now`
  // (any nanosecond clock that does not jump: the gap timers use it).
  void on_datagram(std::int64_t now, Feed feed,
                   std::span<const std::byte> datagram);

  // Gap timers and pending resyncs: call it every loop of the thread.
  void tick(std::int64_t now);

  [[nodiscard]] const BookBuilder &books() const noexcept { return books_; }
  [[nodiscard]] const SequencerStats &sequencer() const noexcept {
    return sequencer_.stats();
  }
  [[nodiscard]] const FeedStats &stats() const noexcept { return stats_; }
  [[nodiscard]] bool stale() const noexcept { return stale_; }
  [[nodiscard]] bool gap_open() const noexcept { return sequencer_.gap_open(); }
  // instruments waiting for a resync, over all rings
  [[nodiscard]] std::size_t dirty() const noexcept;

private:
  struct Handler {
    FeedHandler &f;
    void on_message(const mold::Session &, std::uint64_t seq,
                    std::span<const std::byte> m, Feed);
    void on_request(std::int64_t now, const mold::Session &s,
                    std::uint64_t first, std::uint16_t count);
    void on_lost(std::int64_t now, const mold::Session &, std::uint64_t first,
                 std::uint64_t count);
    void on_session(std::int64_t now, SessionChange why, const mold::Session &);
  };

  // Per locate: clean; dirty (listed in pending); or clean again but still
  // listed, so that each locate is listed at most once and pending never
  // grows past the number of instruments (no allocation on the hot path).
  enum Mark : std::uint8_t { kClean, kDirty, kListed };

  struct Consumer {
    BboRing *ring;
    // by locate
    std::vector<std::uint8_t> mark;
    // listed locates, in the order they went dirty
    std::vector<std::uint16_t> pending;
  };

  static void make_dirty(Consumer &c, std::uint16_t locate);

  BboRecord record(std::uint16_t locate, const Bbo &bbo,
                   std::uint8_t flags) const noexcept;

  void publish(const BboRecord &r);

  void resync(Consumer &c);

  void mark_all_dirty();

  Config config_;
  Handler handler_{*this};
  BookBuilder books_;
  Sequencer<Handler> sequencer_;
  std::vector<Consumer> consumers_;
  FeedStats stats_;
  bool stale_ = false;
  std::int64_t now_ = 0;            // of the datagram being processed
  std::uint64_t last_sequence_ = 0; // of the last message applied
  std::uint64_t last_timestamp_ = 0;
};

} // namespace hft::md
