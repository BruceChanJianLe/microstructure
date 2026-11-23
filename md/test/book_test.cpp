#include "hft/md/book.hpp"
#include "hft/md/book_builder.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace hft::md;
using hft::core::Side;

// Encodes one ITCH message and applies it; the BBO update, if there was one.
class Feed {
public:
  explicit Feed(BookBuilder &b) : b_(b) {}
  template <class Message> std::optional<BboUpdate> send(Message m) {
    m.header.locate = locate;
    m.header.timestamp = 34'200'000'000'000 + seq_;
    std::array<std::byte, 64> buf{};
    const std::size_t n = itch::encode(m, buf);
    BboUpdate u;
    if (b_.apply(std::span<const std::byte>(buf.data(), n), ++seq_, u))
      return u;
    return std::nullopt;
  }
  std::uint16_t locate = 1;

private:
  BookBuilder &b_;
  std::uint64_t seq_ = 0;
};

itch::AddOrder add(std::uint64_t ref, char side, std::uint32_t price,
                   std::uint32_t shares) {
  return {{}, ref, side, shares, itch::alpha<8>("TEST"), price};
}

constexpr Quote none{};

// The Labs 49-50 audit's ten operations, with the best bid and offer and both
// digests after each, computed by an independent Python model of the book.
TEST(BookBuilder, ReproducesTheGoldenBookStepByStep) {
  BookBuilder b({{"TEST"}, 64});
  ASSERT_TRUE(b.subscribe(1, "TEST"));
  Feed f(b);
  std::vector<std::optional<BboUpdate>> updates;
  updates.push_back(f.send(add(1, 'B', 1000000, 100)));
  updates.push_back(f.send(add(2, 'B', 999900, 200)));
  updates.push_back(f.send(add(3, 'S', 1000100, 150)));
  updates.push_back(f.send(add(4, 'B', 1000000, 50)));
  updates.push_back(f.send(itch::OrderExecuted{{}, 1, 40, 1}));
  updates.push_back(f.send(itch::OrderCancel{{}, 4, 50}));
  updates.push_back(f.send(itch::OrderReplace{{}, 3, 5, 150, 1000200}));
  updates.push_back(f.send(add(6, 'S', 1000100, 10)));
  updates.push_back(f.send(itch::OrderDelete{{}, 2}));
  // ...and after each, as reported (nullopt: the top of the book did not
  // change)
  const std::array<std::optional<Bbo>, 9> expected = {
      Bbo{{1000000, 100}, none},
      std::nullopt, // a deeper bid
      Bbo{{1000000, 100}, {1000100, 150}},
      Bbo{{1000000, 150}, {1000100, 150}},
      Bbo{{1000000, 110}, {1000100, 150}},
      Bbo{{1000000, 60}, {1000100, 150}},
      Bbo{{1000000, 60}, {1000200, 150}},
      Bbo{{1000000, 60}, {1000100, 10}},
      std::nullopt, // the deeper bid leaves
  };
  for (std::size_t i = 0; i < expected.size(); ++i) {
    SCOPED_TRACE(i);
    ASSERT_EQ(updates[i].has_value(), expected[i].has_value());
    if (expected[i]) {
      EXPECT_EQ(updates[i]->bbo, *expected[i]);
      EXPECT_EQ(updates[i]->sequence, i + 1);
      EXPECT_EQ(updates[i]->locate, 1);
    }
  }
  // the last bid leaves
  const auto last = f.send(itch::OrderExecuted{{}, 1, 60, 2});
  ASSERT_TRUE(last.has_value());
  EXPECT_EQ(last->bbo, (Bbo{none, {1000100, 10}}));
  EXPECT_EQ(b.book(1)->digest(), 0xa9e18700af5e6bcaull);
  EXPECT_EQ(b.book(1)->full_digest(), 0x262fd95afd80477aull);
  EXPECT_EQ(b.live_orders(), 2u); // 5 and 6
  EXPECT_EQ(b.stats().unknown_order + b.stats().over_execution, 0u);
}

TEST(BookBuilder, DigestsMatchTheGoldenValuesAfterEveryStep) {
  BookBuilder b({{"TEST"}, 64});
  b.subscribe(1, "TEST");
  Feed f(b);
  const std::array<std::uint64_t, 10> incremental = {
      0x3937bf9cb1ec466full, 0x550d447b7fd21d9dull, 0x287243f0bde2b9a6ull,
      0x474d282889bec7bfull, 0x17372887035c0074ull, 0x1cfa19ac41e26568ull,
      0xdb3bb16380524d1full, 0xf376a137b3303529ull, 0xd7a11c58e54a5dfbull,
      0xa9e18700af5e6bcaull};
  const std::array<std::uint64_t, 10> full = {
      0x4d355f7380ef4d2dull, 0x5ccc72e97d1573a8ull, 0xcd9356cb579dcd32ull,
      0x97e71bf15214a4ebull, 0xc75501db9978def3ull, 0x4d7eeaa52910d03aull,
      0xcd7256d51a6c6159ull, 0xb24326f0fe5858b3ull, 0x4072fcce6683e1daull,
      0x262fd95afd80477aull};
  std::size_t step = 0;
  const auto check = [&] {
    SCOPED_TRACE(step);
    EXPECT_EQ(b.book(1)->digest(), incremental[step]);
    EXPECT_EQ(b.book(1)->full_digest(), full[step]);
    ++step;
  };
  f.send(add(1, 'B', 1000000, 100)), check();
  f.send(add(2, 'B', 999900, 200)), check();
  f.send(add(3, 'S', 1000100, 150)), check();
  f.send(add(4, 'B', 1000000, 50)), check();
  f.send(itch::OrderExecuted{{}, 1, 40, 1}), check();
  f.send(itch::OrderCancel{{}, 4, 50}), check();
  f.send(itch::OrderReplace{{}, 3, 5, 150, 1000200}), check();
  f.send(add(6, 'S', 1000100, 10)), check();
  f.send(itch::OrderDelete{{}, 2}), check();
  f.send(itch::OrderExecuted{{}, 1, 60, 2}), check();
}

// The Labs 43-44 audit's golden stream: two instruments, queue positions,
// an execution at another price, a hidden trade, a locked book and an unknown
// reference, with the reported best bid and offer after each message, from
// its own Python reference model.
TEST(BookBuilder, ReproducesTheTwoInstrumentGoldenStream) {
  BookBuilder b({{"AAA", "BBB"}, 64});
  Feed f(b);
  struct Step {
    std::uint16_t locate;
    std::optional<Bbo> bbo; // nullopt: no update reported
  };
  std::vector<std::pair<std::optional<BboUpdate>, Step>> steps;
  const auto send = [&](std::uint16_t locate, auto message,
                        std::optional<Bbo> expected) {
    f.locate = locate;
    steps.emplace_back(f.send(message), Step{locate, expected});
  };
  itch::StockDirectory dir;
  dir.stock = itch::alpha<8>("AAA");
  send(1, dir, std::nullopt);
  dir.stock = itch::alpha<8>("BBB");
  send(2, dir, std::nullopt);
  send(1, add(101, 'B', 1000000, 100), Bbo{{1000000, 100}, none});
  send(1, add(102, 'S', 1000500, 200), Bbo{{1000000, 100}, {1000500, 200}});
  send(2, add(201, 'B', 500000, 300), Bbo{{500000, 300}, none});
  send(1, add(103, 'B', 1000000, 50), Bbo{{1000000, 150}, {1000500, 200}});
  itch::AddOrder mpid = add(104, 'B', 1000000, 70);
  mpid.header.type = 'F';
  mpid.attribution = itch::alpha<4>("MPID");
  send(1, mpid, Bbo{{1000000, 220}, {1000500, 200}});
  // deeper
  send(1, add(105, 'B', 999900, 400), std::nullopt);
  send(1, itch::OrderCancel{{}, 103, 20}, Bbo{{1000000, 200}, {1000500, 200}});
  // same price and size: back of the queue
  send(1, itch::OrderReplace{{}, 101, 106, 100, 1000000}, std::nullopt);
  send(1, itch::OrderExecuted{{}, 103, 30, 1},
       Bbo{{1000000, 170}, {1000500, 200}});
  send(1, itch::OrderExecutedWithPrice{{}, 104, 20, 2, 'Y', 999800},
       Bbo{{1000000, 150}, {1000500, 200}});
  // hidden
  send(1, itch::Trade{{}, 0, 'B', 500, itch::alpha<8>("AAA"), 1000200, 3},
       std::nullopt);
  send(1, itch::OrderExecuted{{}, 104, 50, 4},
       Bbo{{1000000, 100}, {1000500, 200}});
  send(1, itch::OrderDelete{{}, 106}, Bbo{{999900, 400}, {1000500, 200}});
  send(2, add(202, 'S', 500100, 100), Bbo{{500000, 300}, {500100, 100}});
  send(1, itch::OrderReplace{{}, 105, 107, 400, 1000300},
       Bbo{{1000300, 400}, {1000500, 200}});
  // locked
  send(1, add(108, 'B', 1000500, 10), Bbo{{1000500, 10}, {1000500, 200}});
  send(1, itch::OrderDelete{{}, 108}, Bbo{{1000300, 400}, {1000500, 200}});
  send(1, itch::OrderReplace{{}, 102, 109, 150, 1000400},
       Bbo{{1000300, 400}, {1000400, 150}});
  // unknown reference
  send(2, itch::OrderDelete{{}, 999}, std::nullopt);
  send(1, itch::OrderExecuted{{}, 107, 400, 5}, Bbo{none, {1000400, 150}});
  send(2, itch::OrderExecuted{{}, 201, 300, 6}, Bbo{none, {500100, 100}});

  for (std::size_t i = 0; i < steps.size(); ++i) {
    SCOPED_TRACE("message " + std::to_string(i + 1));
    const auto &[got, want] = steps[i];
    ASSERT_EQ(got.has_value(), want.bbo.has_value());
    if (got) {
      EXPECT_EQ(got->bbo, *want.bbo);
      EXPECT_EQ(got->locate, want.locate);
      EXPECT_EQ(got->sequence, i + 1);
    }
  }
  const auto &st = b.stats();
  EXPECT_EQ(st.messages, 23u);
  EXPECT_EQ(st.book_changes, 19u);
  EXPECT_EQ(st.bbo_changes, 17u);
  EXPECT_EQ(st.unknown_order, 1u);
  // message 18
  EXPECT_EQ(st.crossed, 1u);
  EXPECT_EQ(st.over_execution + st.duplicate_order + st.malformed +
                st.book_mismatch + st.wrong_instrument,
            0u);
  // 109 and 202
  EXPECT_EQ(b.live_orders(), 2u);
}

TEST(BookBuilder, NeverTouchesAnotherInstrumentsOrder) {
  BookBuilder b({{"AAA", "BBB"}, 64});
  b.subscribe(1, "AAA");
  b.subscribe(2, "BBB");
  Feed f(b);
  f.locate = 1;
  f.send(add(1, 'B', 1000, 100));
  f.locate = 2;
  f.send(add(2, 'B', 500, 50));
  // order 1 is AAA's
  EXPECT_FALSE(f.send(itch::OrderExecuted{{}, 1, 10, 1}).has_value());
  EXPECT_FALSE(f.send(itch::OrderDelete{{}, 1}).has_value());
  EXPECT_EQ(b.stats().wrong_instrument, 2u);
  // untouched
  EXPECT_EQ(b.book(1)->bbo().bid, (Quote{1000, 100}));
  EXPECT_EQ(b.book(2)->bbo().bid, (Quote{500, 50}));
}

TEST(BookBuilder, FollowsOnlyTheSymbolsItWasGiven) {
  BookBuilder b({{"AAPL", "MSFT"}, 64});
  Feed f(b);
  // The Stock Directory names the locates of the day.
  itch::StockDirectory dir;
  dir.stock = itch::alpha<8>("MSFT");
  f.locate = 7;
  f.send(dir);
  dir.stock = itch::alpha<8>("IBM");
  f.locate = 8;
  f.send(dir);
  EXPECT_EQ(b.locate_of("MSFT"), 7);
  EXPECT_EQ(b.locate_of("AAPL"), 0); // no directory message yet
  ASSERT_NE(b.book(7), nullptr);
  EXPECT_EQ(b.book(8), nullptr); // IBM was not asked for

  f.locate = 8;
  EXPECT_FALSE(f.send(add(1, 'B', 1000, 10)).has_value());
  f.locate = 7;
  EXPECT_TRUE(f.send(add(2, 'B', 2000, 20)).has_value());
  EXPECT_EQ(b.live_orders(), 1u); // IBM's order was never stored
}

TEST(BookBuilder, CountsWhatContradictsTheBookWithoutThrowing) {
  BookBuilder b({{"TEST"}, 64});
  b.subscribe(1, "TEST");
  Feed f(b);
  f.send(add(1, 'B', 1000, 100));
  f.send(itch::OrderExecuted{{}, 99, 10, 1}); // never added: missed in a gap
  f.send(itch::OrderDelete{{}, 98});
  f.send(itch::OrderReplace{{}, 97, 96, 10, 1000});
  EXPECT_EQ(b.stats().unknown_order, 3u);
  f.send(add(1, 'S', 2000, 5)); // reference already live
  EXPECT_EQ(b.stats().duplicate_order, 1u);
  const auto u = f.send(itch::OrderExecuted{{}, 1, 150, 2}); // only 100 left
  EXPECT_EQ(b.stats().over_execution, 1u);
  ASSERT_TRUE(u.has_value());
  EXPECT_EQ(u->bbo, Bbo{}); // the order is gone either way
  EXPECT_EQ(b.live_orders(), 0u);
}

TEST(BookBuilder, AReplaceIsReportedOnceWithBothHalvesApplied) {
  BookBuilder b({{"TEST"}, 64});
  b.subscribe(1, "TEST");
  Feed f(b);
  f.send(add(1, 'S', 1010, 100));
  f.send(add(2, 'S', 1020, 100));
  // Replace the best ask with one at the same price but larger: the top
  // changes from 1010x100 to 1010x300, never to 1020x100 in between.
  const auto u = f.send(itch::OrderReplace{{}, 1, 3, 300, 1010});
  ASSERT_TRUE(u.has_value());
  EXPECT_EQ(u->bbo.ask, (Quote{1010, 300}));
  // the first add and the replace; the deeper ask changed no top
  EXPECT_EQ(b.stats().bbo_changes, 2u);
}

// A reference model of the same book: std::map levels from a list of orders.
struct Model {
  struct O {
    Side side;
    std::int64_t price;
    std::uint32_t shares;
  };
  std::map<std::uint64_t, O> orders;
  Bbo bbo() const {
    std::map<std::int64_t, std::uint64_t> bids, asks;
    for (const auto &[ref, o] : orders)
      (o.side == Side::buy ? bids : asks)[o.price] += o.shares;
    Bbo b;
    if (!bids.empty())
      b.bid = {bids.rbegin()->first, bids.rbegin()->second};
    if (!asks.empty())
      b.ask = {asks.begin()->first, asks.begin()->second};
    return b;
  }
  std::uint64_t digest() const {
    std::map<std::pair<int, std::int64_t>,
             std::pair<std::uint64_t, std::uint32_t>>
        levels;
    for (const auto &[ref, o] : orders) {
      auto &lv = levels[{o.side == Side::buy ? 0 : 1, o.price}];
      lv.first += o.shares;
      ++lv.second;
    }
    std::uint64_t d = 0;
    for (const auto &[k, lv] : levels) {
      d += detail::level_term(k.first == 0 ? Side::buy : Side::sell, k.second,
                              lv.first, lv.second);
    }
    return d;
  }
};

TEST(BookBuilder, AgreesWithAReferenceModelUnderRandomOrderFlow) {
  BookBuilder b({{"TEST"}, 4096});
  b.subscribe(1, "TEST");
  Feed f(b);
  Model m;
  std::mt19937_64 rng(2026);
  std::uint64_t next_ref = 1;
  for (int i = 0; i < 50'000; ++i) {
    const int op = m.orders.empty() ? 0 : static_cast<int>(rng() % 10);
    auto pick = [&] {
      auto it = m.orders.begin();
      std::advance(it, static_cast<long>(rng() % m.orders.size()));
      return it;
    };
    // add, around a mid of 100.00
    if (op <= 3 && m.orders.size() < 2000) {
      const char side = rng() % 2 ? 'B' : 'S';
      const auto price = static_cast<std::uint32_t>(
          side == 'B' ? 1'000'000 - 100 * (rng() % 40)
                      : 1'000'100 + 100 * (rng() % 40));
      const auto shares = static_cast<std::uint32_t>(1 + rng() % 500);
      f.send(add(next_ref, side, price, shares));
      m.orders[next_ref++] = {side == 'B' ? Side::buy : Side::sell, price,
                              shares};
    } else if (op <= 5) { // execute or cancel part or all
      auto it = pick();
      const auto shares =
          static_cast<std::uint32_t>(1 + rng() % it->second.shares);
      if (op == 4)
        f.send(itch::OrderExecuted{{}, it->first, shares, 1});
      else
        f.send(itch::OrderCancel{{}, it->first, shares});
      it->second.shares -= shares;
      if (it->second.shares == 0)
        m.orders.erase(it);
    } else if (op <= 7) { // delete
      auto it = pick();
      f.send(itch::OrderDelete{{}, it->first});
      m.orders.erase(it);
    } else { // replace: new reference, same side, new size and price
      auto it = pick();
      const Model::O o = it->second;
      const auto price = static_cast<std::uint32_t>(
          o.side == Side::buy ? 1'000'000 - 100 * (rng() % 40)
                              : 1'000'100 + 100 * (rng() % 40));
      const auto shares = static_cast<std::uint32_t>(1 + rng() % 500);
      f.send(itch::OrderReplace{{}, it->first, next_ref, shares, price});
      m.orders.erase(it);
      m.orders[next_ref++] = {o.side, price, shares};
    }
    ASSERT_EQ(b.book(1)->bbo(), m.bbo()) << "step " << i;
    ASSERT_EQ(b.book(1)->digest(), m.digest()) << "step " << i;
  }
  EXPECT_EQ(b.live_orders(), m.orders.size());
  const auto &s = b.stats();
  EXPECT_EQ(s.unknown_order + s.over_execution + s.duplicate_order +
                s.store_full + s.book_full + s.malformed,
            0u);
}

TEST(BookBuilder, ClearStartsOverButKeepsTheSubscriptions) {
  BookBuilder b({{"TEST"}, 64});
  b.subscribe(1, "TEST");
  Feed f(b);
  f.send(add(1, 'B', 1000, 10));
  b.clear();
  EXPECT_EQ(b.live_orders(), 0u);
  EXPECT_EQ(b.book(1)->bbo(), Bbo{});
  EXPECT_EQ(b.book(1)->digest(), 0u);
  // the same reference is new again
  EXPECT_TRUE(f.send(add(1, 'B', 1000, 10)).has_value());
}

} // namespace
