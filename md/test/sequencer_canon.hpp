#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "hft/md/itch.hpp"
#include "hft/md/moldudp64.hpp"
#include "hft/md/sequencer.hpp"

namespace hft::md::test {

struct Event {
  // 'P' packet, 'T' tick
  char kind = 'P';
  std::int64_t t_us = 0;
  // 'A', 'B' or 'R'
  char feed = 'A';
  std::string session;
  std::uint64_t seq = 0;
  std::uint32_t count = 0;
};

inline std::vector<std::string> run_case(const std::string &name,
                                         std::size_t window,
                                         const std::vector<Event> &events) {
  struct Recorder {
    std::vector<std::pair<std::string, std::uint64_t>> delivered;
    std::vector<std::string> requests, lost, sessions;
    std::uint64_t wrong_payload = 0;

    static std::string name_of(const mold::Session &s) {
      return std::string(itch::trimmed(s));
    }
    void on_message(const mold::Session &s, std::uint64_t seq,
                    std::span<const std::byte> m, Feed) {
      struct Ref {
        std::uint64_t ref = ~0ull;
        void on(const itch::OrderDelete &d) { ref = d.order_ref; }
      } r;
      itch::decode(m, r);
      if (r.ref != seq) {
        ++wrong_payload;
      }

      delivered.emplace_back(name_of(s), seq);
    }
    void on_request(std::int64_t now, const mold::Session &s,
                    std::uint64_t first, std::uint16_t count) {
      requests.push_back(std::to_string(now / 1000) + ":" + name_of(s) + ":" +
                         std::to_string(first) + "+" + std::to_string(count));
    }
    void on_lost(std::int64_t now, const mold::Session &s, std::uint64_t first,
                 std::uint64_t count) {
      lost.push_back(std::to_string(now / 1000) + ":" + name_of(s) + ":" +
                     std::to_string(first) + "+" + std::to_string(count));
    }
    void on_session(std::int64_t now, SessionChange why,
                    const mold::Session &s) {
      static constexpr const char *kWhy[] = {"start", "after_end_of_session",
                                             "after_silence", "end_of_session"};
      sessions.push_back(std::to_string(now / 1000) + ":" +
                         kWhy[static_cast<int>(why)] + ":" + name_of(s));
    }
  } rec;

  SequencerConfig config;
  config.window = window;
  config.gap_wait_ns = 100'000;
  config.retry_ns = 1'000'000;
  config.max_retries = 2;
  config.max_request = 1000;
  config.session_timeout_ns = 3'000'000'000;
  Sequencer<Recorder> seq(config, rec);

  for (const Event &e : events) {
    const std::int64_t now = e.t_us * 1000;
    if (e.kind == 'T') {
      seq.tick(now);
      continue;
    }

    const auto session = itch::alpha<10>(e.session);
    const Feed feed = e.feed == 'A'   ? Feed::a
                      : e.feed == 'B' ? Feed::b
                                      : Feed::retransmission;
    if (e.count == 0 || e.count == mold::kEndOfSession) {
      const auto hb =
          mold::heartbeat(session, e.seq, e.count == mold::kEndOfSession);
      seq.on_datagram(now, feed, hb);
      continue;
    }
    mold::PacketBuilder b;
    b.begin(session, e.seq);
    for (std::uint32_t i = 0; i < e.count; ++i)
      b.add_message(itch::OrderDelete{{0, 1, 0, 0}, e.seq + i});
    seq.on_datagram(now, feed, b.finish());
  }

  const auto join = [](const std::vector<std::string> &v) {
    std::string out;
    for (const auto &s : v)
      out += (out.empty() ? "" : " ") + s;
    return out.empty() ? std::string("-") : out;
  };
  std::string delivered;
  for (std::size_t i = 0; i < rec.delivered.size();) {
    const std::string &s = rec.delivered[i].first;
    delivered += (delivered.empty() ? "" : " ") + s + ":";
    for (bool first = true;
         i < rec.delivered.size() && rec.delivered[i].first == s;
         ++i, first = false) {
      delivered += (first ? "" : ",") + std::to_string(rec.delivered[i].second);
    }
  }
  const SequencerStats &st = seq.stats();
  const std::map<std::string, std::uint64_t> counters = {
      {"duplicate", st.duplicate},
      {"late_after_loss", st.late_after_loss},
      {"overflow", st.overflow},
      {"malformed", st.malformed},
      {"implausible", st.implausible},
      {"foreign_session", st.foreign_session},
      {"stale_session", st.stale_session},
      {"heartbeat", st.heartbeat},
      {"end_of_session", st.end_of_session},
      {"wrong_payload", rec.wrong_payload}};
  std::string co;
  for (const auto &[k, v] : counters) {
    if (v != 0) {
      co += (co.empty() ? "" : " ") + k + "=" + std::to_string(v);
    }
  }
  std::string won;
  const char *feeds = "ABR";
  for (int f = 0; f < 3; ++f) {
    if (st.won[static_cast<std::size_t>(f)] != 0) {
      won += (won.empty() ? "" : " ") + std::string(1, feeds[f]) + "=" +
             std::to_string(st.won[static_cast<std::size_t>(f)]);
    }
  }
  return {name + " delivered " + (delivered.empty() ? "-" : delivered),
          name + " requests " + join(rec.requests),
          name + " lost " + join(rec.lost),
          name + " sessions " + join(rec.sessions),
          name + " counters " + (co.empty() ? "-" : co),
          name + " won " + (won.empty() ? "-" : won)};
}

} // namespace hft::md::test
