#include "hft/md/feed_handler.hpp"

#include <utility>

namespace hft::md {

FeedHandler::FeedHandler(Config config, std::span<BboRing *const> rings)
    : config_(std::move(config)), books_(config_.books),
      sequencer_(config_.sequencer, handler_) {
  consumers_.reserve(rings.size());
  for (BboRing *ring : rings) {
    Consumer c{ring, std::vector<std::uint8_t>(65536, kClean), {}};
    c.pending.reserve(config_.books.symbols.size());
    consumers_.push_back(std::move(c));
  }
}

void FeedHandler::on_datagram(std::int64_t now, Feed feed,
                              std::span<const std::byte> datagram) {
  ++stats_.datagrams;
  now_ = now;
  sequencer_.on_datagram(now, feed, datagram);
}

void FeedHandler::tick(std::int64_t now) {
  now_ = now;
  sequencer_.tick(now);
  for (Consumer &c : consumers_) {
    if (!c.pending.empty()) {
      resync(c);
    }
  }
}

std::size_t FeedHandler::dirty() const noexcept {
  std::size_t n = 0;
  for (const Consumer &c : consumers_) {
    n += c.pending.size();
  }
  return n;
}

BboRecord FeedHandler::record(std::uint16_t locate, const Bbo &bbo,
                              std::uint8_t flags) const noexcept {
  BboRecord r;
  r.locate = locate;
  r.flags = static_cast<std::uint8_t>(flags | (stale_ ? BboRecord::kStale : 0));
  r.sequence = last_sequence_;
  r.timestamp = last_timestamp_;
  r.received_ns = now_;
  r.bid_price = bbo.bid.price;
  r.bid_shares = bbo.bid.shares;
  r.ask_price = bbo.ask.price;
  r.ask_shares = bbo.ask.shares;
  return r;
}

void FeedHandler::publish(const BboRecord &r) {
  for (Consumer &c : consumers_) {
    // older dirty states first, while there is room
    if (!c.pending.empty()) {
      resync(c);
    }

    if (c.ring->try_push(r)) {
      ++stats_.records;
      if (c.mark[r.locate] == kDirty) {
        // this record is the current state
        c.mark[r.locate] = kListed;
      }
    } else {
      ++stats_.ring_full;
      make_dirty(c, r.locate);
    }
  }
}

void FeedHandler::make_dirty(Consumer &c, std::uint16_t locate) {
  if (c.mark[locate] == kClean) {
    c.pending.push_back(locate);
  }
  c.mark[locate] = kDirty;
}

// Pushes the current state of the dirty instruments, oldest first, until the
// ring is full again.
void FeedHandler::resync(Consumer &c) {
  std::size_t done = 0;
  for (; done < c.pending.size(); ++done) {
    const std::uint16_t locate = c.pending[done];
    const BookBuilder::BookType *book = books_.book(locate);
    if (c.mark[locate] == kDirty && book != nullptr) {
      if (!c.ring->try_push(record(locate, book->bbo(), BboRecord::kResync))) {
        break;
      }
      ++stats_.records;
      ++stats_.resyncs;
    }
    // pushed, or a later record already carried its current state
    c.mark[locate] = kClean;
  }
  c.pending.erase(c.pending.begin(),
                  c.pending.begin() + static_cast<std::ptrdiff_t>(done));
}

void FeedHandler::mark_all_dirty() {
  for (Consumer &c : consumers_) {
    for (const auto &symbol : config_.books.symbols) {
      const std::uint16_t locate = books_.locate_of(symbol);
      if (locate != 0) {
        make_dirty(c, locate);
      }
    }
    resync(c);
  }
}

void FeedHandler::Handler::on_message(const mold::Session &, std::uint64_t seq,
                                      std::span<const std::byte> m, Feed) {
  BboUpdate u;
  const bool changed = f.books_.apply(m, seq, u);
  f.last_sequence_ = seq;
  if (m.size() >= 11) {
    f.last_timestamp_ = core::load_be48(m.data() + 5);
  }

  if (changed) {
    f.publish(f.record(u.locate, u.bbo, 0));
  }
}

void FeedHandler::Handler::on_request(std::int64_t, const mold::Session &s,
                                      std::uint64_t first,
                                      std::uint16_t count) {
  if (f.config_.request) {
    f.config_.request(s, first, count);
  }
}

void FeedHandler::Handler::on_lost(std::int64_t, const mold::Session &,
                                   std::uint64_t, std::uint64_t) {
  if (f.stale_) {
    return;
  }

  f.stale_ = true;
  f.mark_all_dirty(); // tell every consumer at once, with the books' current
                      // state
}

void FeedHandler::Handler::on_session(std::int64_t, SessionChange why,
                                      const mold::Session &) {
  if (why == SessionChange::after_end_of_session ||
      why == SessionChange::after_silence) {
    // a new session numbers everything afresh: a new day
    f.books_.clear();
    f.stale_ = false;
  }
}

} // namespace hft::md
