#include "hft/md/feed_handler.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "hft/md/synthetic_market.hpp"

namespace {

using namespace hft::md;

const std::vector<std::string> kSymbols = {"AAPL", "MSFT", "NVDA"};

// The synthetic market, cut into MoldUDP64 packets of up to `per_packet`
// messages.
std::vector<std::vector<std::byte>>
packets(std::size_t messages, std::size_t per_packet, std::uint64_t seed = 3) {
  SyntheticMarket market({kSymbols, seed});
  mold::PacketBuilder b;
  std::vector<std::vector<std::byte>> out;
  std::uint64_t seq = 1;
  std::array<std::byte, 64> m{};
  for (std::size_t i = 0; i < messages;) {
    b.begin(itch::alpha<10>("TEST000001"), seq);
    for (std::size_t k = 0; k < per_packet && i < messages; ++k, ++i) {
      const std::size_t n = market.next(m, 1'000'000 + i);
      EXPECT_TRUE(b.add(std::span<const std::byte>(m.data(), n)));
    }
    seq = b.next_sequence();
    const auto p = b.finish();
    out.emplace_back(p.begin(), p.end());
  }
  return out;
}

// What a consumer last saw for each instrument.
struct Consumer {
  std::map<std::uint16_t, BboRecord> last;
  std::size_t records = 0;
  void drain(BboRing &ring) {
    while (const BboRecord *r = ring.front()) {
      last[r->locate] = *r;
      ++records;
      ring.pop();
    }
  }
};

Bbo bbo_of(const BboRecord &r) {
  return {{r.bid_price, r.bid_shares}, {r.ask_price, r.ask_shares}};
}

FeedHandler::Config config() {
  FeedHandler::Config c;
  c.books = {kSymbols, 1 << 16};
  return c;
}

TEST(FeedHandler, TwoLossyFeedsStillGiveTheConsumerExactBooks) {
  auto ring = std::make_unique<BboRing>();
  BboRing *rings[] = {ring.get()};
  FeedHandler handler(config(), rings);
  Consumer consumer;
  const auto stream = packets(50'000, 8);
  std::int64_t now = 0;
  for (std::size_t i = 0; i < stream.size(); ++i) {
    now += 1'000;
    // A loses one packet in 7
    if (i % 7 != 3)
      handler.on_datagram(now, Feed::a, stream[i]);
    // B another one, never the same
    if (i % 7 != 5)
      handler.on_datagram(now, Feed::b, stream[i]);
    handler.tick(now);
    consumer.drain(*ring);
  }
  const auto &seq = handler.sequencer();
  EXPECT_EQ(seq.delivered, 50'000u);
  EXPECT_EQ(seq.requests + seq.lost, 0u);
  EXPECT_FALSE(handler.stale());
  const auto &st = handler.books().stats();
  EXPECT_EQ(st.unknown_order + st.over_execution + st.book_mismatch +
                st.malformed,
            0u);
  for (const auto &s : kSymbols) {
    const std::uint16_t locate = handler.books().locate_of(s);
    ASSERT_NE(locate, 0) << s;
    ASSERT_EQ(consumer.last.count(locate), 1u) << s;
    EXPECT_EQ(bbo_of(consumer.last[locate]),
              handler.books().book(locate)->bbo())
        << s;
  }
}

TEST(FeedHandler, ASlowConsumerCatchesUpWithTheCurrentStateNeverAStaleOne) {
  auto ring = std::make_unique<BboRing>();
  BboRing *rings[] = {ring.get()};
  FeedHandler handler(config(), rings);
  const auto stream = packets(100'000, 8);
  std::int64_t now = 0;
  // nobody reads meanwhile
  for (const auto &p : stream)
    handler.on_datagram(now += 100, Feed::a, p);
  EXPECT_GT(handler.stats().ring_full, 0u);
  EXPECT_GT(handler.dirty(), 0u);
  Consumer consumer;
  for (int i = 0; i < 100 && (handler.dirty() > 0 || ring->front() != nullptr);
       ++i) {
    consumer.drain(*ring);
    handler.tick(now += 100);
  }
  consumer.drain(*ring);
  EXPECT_EQ(handler.dirty(), 0u);
  EXPECT_GT(handler.stats().resyncs, 0u);
  for (const auto &s : kSymbols) {
    const std::uint16_t locate = handler.books().locate_of(s);
    EXPECT_EQ(bbo_of(consumer.last.at(locate)),
              handler.books().book(locate)->bbo())
        << s;
  }
}

TEST(FeedHandler, ALossOnBothFeedsMarksEveryBookStaleAndTellsTheConsumer) {
  auto ring = std::make_unique<BboRing>();
  BboRing *rings[] = {ring.get()};
  FeedHandler handler(config(), rings); // no re-request server
  Consumer consumer;
  const auto stream = packets(5'000, 8);
  std::int64_t now = 0;
  for (std::size_t i = 0; i < stream.size(); ++i) {
    now += 1'000;
    if (i != 300) { // gone on both feeds
      handler.on_datagram(now, Feed::a, stream[i]);
      handler.on_datagram(now, Feed::b, stream[i]);
    }
    handler.tick(now);
    consumer.drain(*ring);
  }
  // past the retries
  for (int i = 0; i < 5; ++i)
    handler.tick(now += 2'000'000);
  consumer.drain(*ring);
  EXPECT_TRUE(handler.stale());
  EXPECT_EQ(handler.sequencer().lost, 8u); // one packet of 8 messages
  for (const auto &s : kSymbols) {
    const std::uint16_t locate = handler.books().locate_of(s);
    EXPECT_TRUE(consumer.last.at(locate).flags & BboRecord::kStale) << s;
  }
}

TEST(FeedHandler, AskTheReRequestServerForWhatBothFeedsMissed) {
  auto ring = std::make_unique<BboRing>();
  BboRing *rings[] = {ring.get()};
  auto c = config();
  std::vector<std::pair<std::uint64_t, std::uint16_t>> asked;
  c.request = [&](const mold::Session &s, std::uint64_t first,
                  std::uint16_t count) {
    EXPECT_EQ(itch::trimmed(s), "TEST000001");
    asked.emplace_back(first, count);
  };
  FeedHandler handler(c, rings);
  const auto stream = packets(800, 8);
  std::int64_t now = 0;
  for (std::size_t i = 0; i < stream.size(); ++i) {
    if (i != 10)
      handler.on_datagram(now += 1'000, Feed::a, stream[i]);
  }
  handler.tick(now += 200'000); // past gap_wait
  ASSERT_EQ(asked.size(), 1u);
  EXPECT_EQ(asked[0].first, 81u); // packet 10 held messages 81-88
  EXPECT_EQ(asked[0].second, 8u);
  // the server's answer
  handler.on_datagram(now += 1'000, Feed::retransmission, stream[10]);
  EXPECT_EQ(handler.sequencer().delivered, 800u);
  EXPECT_FALSE(handler.stale());
}

TEST(FeedHandler, ANewSessionStartsTheBooksAfresh) {
  auto ring = std::make_unique<BboRing>();
  BboRing *rings[] = {ring.get()};
  FeedHandler handler(config(), rings);
  const auto stream = packets(1'000, 8);
  std::int64_t now = 0;
  for (const auto &p : stream)
    handler.on_datagram(now += 1'000, Feed::a, p);
  ASSERT_GT(handler.books().live_orders(), 0u);
  const auto end = mold::heartbeat(itch::alpha<10>("TEST000001"), 1'001,
                                   /*end_of_session=*/true);
  handler.on_datagram(now += 1'000, Feed::a, end);
  mold::PacketBuilder b;
  b.begin(itch::alpha<10>("TEST000002"), 1);
  b.add_message(itch::SystemEvent{{0, 0, 0, 5}, 'O'});
  handler.on_datagram(now += 1'000, Feed::a, b.finish());
  EXPECT_EQ(handler.books().live_orders(), 0u);
  EXPECT_FALSE(handler.stale());
}

} // namespace
