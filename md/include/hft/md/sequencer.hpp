#pragma once

// Sequencer: two MoldUDP64 feeds in, one gap-free stream of messages out.
//
// An exchange sends the same feed twice, A and B, on separate networks, so a
// packet lost on one usually arrives on the other. The Sequencer takes the
// packets of both (and the answers of a re-request server, R) in arrival
// order and delivers every message exactly once, in sequencer order:
//
// seq <  next         a copy already delivered: counted, ignored
// seq == next         delivered, then everything buffered behind it
// seq <  next + W     ahead of a hole: copied into the reorder buffer
// further ahead       dropped and counted: it will be requested
//
// A hole is first given gap_wait for the other feed to fill it; then the
// missing run is requested from the re-request server, again every retry
// max_retires times; then it is declared lost, skipped, and what was buffered
// behind it is delivered. A heartbeat whose next number is ahead of `next`
// reveals a lost tail even when the feed is quiet. Sessions: the first one
// seen is adopted; another only after End of Session or session_timeout of
// silence; a session once left is never re-entered.
//
// Like the FIX Session, it has no I/O and no clock: it is given
// datagrams and the time, and reports through a Handler, so every rule is a
// unit test. Nothing allocates after constrcution. Its behaviour is checked
// against an independent Python model of the same rules
// (md/test/sequencer_model.py), case by case and on random streams.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

#include "hft/md/moldudp64.hpp"

namespace hft::md {

enum class Feed : std::uint8_t { a, b, retransmission };

enum class SessionChange : std::uint8_t {
  start,
  after_end_of_session,
  after_silence,
  end_of_session
};

struct SequencerConfig {
  // reorder buffer slots, a power of two
  std::size_t window = 4096;
  // how long the other feed gets to fill a hole
  std::int64_t gap_wait_ns = 100'000;
  // between requests for the same hole
  std::int64_t retry_ns = 1'000'000;
  // requests after the first, before declaring loss
  int max_retries = 2;
  // messages per request
  std::uint16_t max_request = 1000;
  // silence after which another session is adopted
  std::int64_t session_timeout_ns = 3'000'000'000;
  // the first number of a session
  std::uint64_t start_sequence = 1;
  // further ahead than this is implausible
  std::uint64_t max_jump = 1'000'000;
};

struct SequencerStats {
  std::uint64_t delivered = 0;
  // messages delivered from A, B, R (first copies)
  std::array<std::uint64_t, 3> won{};
  // copies of messages already delivered
  std::uint64_t duplicate = 0;
  // copies of messages already declared lost
  std::uint64_t late_after_loss = 0;
  // beyond the reorder window (or longer than a slot)
  std::uint64_t overflow = 0;
  // datagrams that are not valid MoldUDP64
  std::uint64_t malformed = 0;
  // sequence numbers absurdly far ahead
  std::uint64_t implausible = 0;
  // another session while ours is live
  std::uint64_t foreign_session = 0;
  // a session we already left
  std::uint64_t stale_session = 0;
  std::uint64_t heartbeat = 0;
  std::uint64_t end_of_session = 0;
  std::uint64_t requests = 0;
  // messages declared lost
  std::uint64_t lost = 0;
};

template <class Handler> class Sequencer {
public:
  // The longest message a slot of the reorder buffer holds
  // ITCH 5.0's longest is 50 bytes
  static constexpr std::size_t kSlotBytes = 64;

  Sequencer(SequencerConfig config, Handler &handler)
      : config_(config), handler_(handler), slots_(config.window) {
    if (config.window == 0 || (config.window & (config.window - 1)) != 0) {
      throw std::invalid_argument("Sequencer window must be a power of two");
    }
    reset_numbers();
  }

  void tick(std::int64_t now) {
    if (!gap_open_) {
      return;
    }

    if (!gap_requested_) {
      if (now - gap_since_ >= config_.gap_wait_ns) {
        request(now);
      }
    } else if (now - gap_requested_at_ >= config_.retry_ns) {
      if (gap_retries_ < config_.max_retries) {
        ++gap_retries_;
        ;
        request(now);
      } else {
        declare_lost(now);
      }
    }
  }

  void on_datagram(std::int64_t now, Feed feed,
                   std::span<const std::byte> datagram) {
    tick(now);
    const mold::PacketView packet(datagram);
    if (!packet.valid()) {
      ++stats_.malformed;
      return;
    }

    const mold::PacketHeader &h = packet.header();
    if (!has_session_) {
      adopt(now, h.session, SessionChange::start);
    } else if (h.session != session_) {
      if (left(h.session)) {
        ++stats_.stale_session;
        return;
      }

      if (ended_) {
        adopt(now, h.session, SessionChange::after_end_of_session);
      } else if (now - last_rx_ >= config_.session_timeout_ns) {
        adopt(now, h.session, SessionChange::after_silence);
      } else {
        ++stats_.foreign_session;
        return;
      }
    }

    if (h.sequence > next_ && h.sequence - next_ > config_.max_jump) {
      ++stats_.implausible;
      return;
    }

    last_rx_ = now;
    if (h.heartbeat() || h.end_of_session()) {
      if (h.heartbeat()) {
        ++stats_.heartbeat;
      } else {
        ++stats_.end_of_session;
        if (!ended_) {
          ended_ = true;
          session_event(now, SessionChange::end_of_session);
        }
      }

      if (h.sequence > 0 && h.sequence - 1 > highest_) {
        highest_ = h.sequence - 1;
      }
    } else {
      packet.for_each([&](std::uint64_t s, std::span<const std::byte> m) {
        accept(s, m, feed);
      });
    }

    update_gap(now);
  }

  [[nodiscard]] const SequencerStats &stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint64_t next() const noexcept { return next_; }
  [[nodiscard]] bool gap_open() const noexcept { return gap_open_; }
  [[nodiscard]] const mold::Session &session() const noexcept {
    return session_;
  }

private:
  struct Slot {
    std::uint64_t seq = 0;
    bool used = false;
    Feed feed = Feed::a;
    std::uint16_t length = 0;
    std::array<std::byte, kSlotBytes> bytes{};
  };

  struct Range {
    std::uint64_t first = 0;
    std::uint64_t count = 0;
  };

  // lost ranges and left sessions kept for counting
  static constexpr std::size_t kRemembered = 64;

  Slot &slot(std::uint64_t s) noexcept {
    return slots_[s & (slots_.size() - 1)];
  }

  bool buffered(std::uint64_t s) noexcept {
    const Slot &x = slot(s);
    return x.used && x.seq == s;
  }

  void accept(std::uint64_t s, std::span<const std::byte> m, Feed feed) {
    if (s < next_) {
      ++(was_lost(s) ? stats_.late_after_loss : stats_.duplicate);
    } else if (s == next_) {
      deliver(s, m, feed);
      drain();
    } else if (s - next_ < slots_.size() && m.size() <= kSlotBytes) {
      Slot &x = slot(s);
      if (x.used && x.seq == s) {
        ++stats_.duplicate;
      } else {
        x.seq = s;
        x.used = true;
        x.feed = feed;
        x.length = static_cast<std::uint16_t>(m.size());
        for (std::size_t i = 0; i < m.size(); ++i) {
          x.bytes[i] = m[i];
        }
      }
    } else {
      ++stats_.overflow;
    }
    if (s > highest_) {
      highest_ = s;
    }
  }

  void deliver(std::uint64_t s, std::span<const std::byte> m, Feed feed) {
    ++stats_.delivered;
    ++stats_.won[static_cast<std::size_t>(feed)];
    next_ = s + 1;
    if constexpr (requires(Handler &h) {
                    h.on_message(session_, s, m, feed);
                  }) {
      handler_.on_message(session_, s, m, feed);
    }
  }

  // Delievers what was buffered right behind `next`
  void drain() {
    while (buffered(next_)) {
      Slot &x = slot(next_);
      x.used = false;
      deliver(next_, std::span<const std::byte>(x.bytes.data(), x.length),
              x.feed);
    }
  }

  std::uint64_t missing_run() noexcept {
    const std::uint64_t limit = highest_ - next_ + 1 < slots_.size()
                                    ? highest_ - next_ + 1
                                    : slots_.size();
    for (std::uint64_t k = 1; k < limit; ++k) {
      if (buffered(next_ + k)) {
        return k;
      }
    }
    return highest_ + 1 - next_;
  }

  void update_gap(std::int64_t now) {
    if (next_ > highest_) {
      gap_open_ = false;
      return;
    }

    if (gap_open_ && gap_first_ == next_) {
      return;
    }

    gap_open_ = true;
    gap_first_ = next_;
    gap_since_ = now;
    gap_requested_ = false;
    gap_retries_ = 0;
    if (next_ <= request_high_) {
      request(now); // part of an answered request is still missing
    }
  }

  void request(std::int64_t now) {
    const std::uint64_t run =
        std::min<std::uint64_t>(missing_run(), config_.max_request);
    ++stats_.requests;
    gap_requested_ = true;
    gap_requested_at_ = now;
    if (next_ + run - 1 > request_high_) {
      request_high_ = next_ + run - 1;
    }

    if constexpr (requires(Handler &h) {
                    h.on_request(now, session_, next_, std::uint16_t{});
                  }) {
      handler_.on_request(now, session_, next_,
                          static_cast<std::uint16_t>(run));
    }
  }

  void lose(std::int64_t now, std::uint64_t run) {
    stats_.lost += run;
    lost_[lost_count_++ % kRemembered] = {next_, run};
    if constexpr (requires(Handler &h) {
                    h.on_lost(now, session_, next_, run);
                  })
      handler_.on_lost(now, session_, next_, run);
    next_ += run;
    drain();
  }

  void declare_lost(std::int64_t now) {
    lose(now, std::min<std::uint64_t>(missing_run(), config_.max_request));
    gap_open_ = false;
    update_gap(now);
  }

  bool was_lost(std::uint64_t s) const noexcept {
    const std::size_t n = lost_count_ < kRemembered ? lost_count_ : kRemembered;
    for (std::size_t i = 0; i < n; ++i) {
      if (s >= lost_[i].first && s - lost_[i].first < lost_[i].count) {
        return true;
      }
    }
    return false;
  }

  bool left(const mold::Session &s) const noexcept {
    const std::size_t n = left_count_ < kRemembered ? left_count_ : kRemembered;
    for (std::size_t i = 0; i < n; ++i) {
      if (left_[i] == s) {
        return true;
      }
    }
    return false;
  }

  void adopt(std::int64_t now, const mold::Session &s, SessionChange why) {
    if (has_session_) {
      // Close the old session: every hole is lost, but what was received
      // behind a hole is still delivered, in order.
      while (next_ <= highest_) {
        lose(now, missing_run());
      }
      left_[left_count_++ % kRemembered] = session_;
    }
    session_ = s;
    has_session_ = true;
    ended_ = false;
    reset_numbers();
    session_event(now, why);
  }

  void session_event(std::int64_t now, SessionChange why) {
    if constexpr (requires(Handler &h) { h.on_session(now, why, session_); }) {
      handler_.on_session(now, why, session_);
    }
  }

  void reset_numbers() noexcept {
    next_ = config_.start_sequence;
    highest_ = config_.start_sequence - 1;
    for (Slot &x : slots_) {
      x.used = false;
    }
    lost_count_ = 0;
    gap_open_ = false;
    request_high_ = 0;
  }

  SequencerConfig config_;
  Handler &handler_;
  std::vector<Slot> slots_;

  mold::Session session_{};
  bool has_session_ = false;
  bool ended_ = false;
  std::int64_t last_rx_ = 0;
  std::array<mold::Session, kRemembered> left_{};
  std::size_t left_count_ = 0;

  std::uint64_t next_ = 1;
  std::uint64_t highest_ = 0;
  std::array<Range, kRemembered> lost_{};
  std::size_t lost_count_ = 0;

  bool gap_open_ = false;
  std::uint64_t gap_first_ = 0;
  std::int64_t gap_since_ = 0;
  bool gap_requested_ = false;
  std::int64_t gap_requested_at_ = 0;
  int gap_retries_ = 0;
  std::uint64_t request_high_ = 0;

  SequencerStats stats_;
};

} // namespace hft::md
