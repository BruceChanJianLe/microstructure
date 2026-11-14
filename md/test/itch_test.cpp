#include "hft/md/itch.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace hft::md::itch;

std::vector<std::byte> from_hex(std::string_view hex) {
  std::vector<std::byte> out;
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
    out.push_back(static_cast<std::byte>(
        std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
  }
  return out;
}

std::string to_hex(std::span<const std::byte> bytes) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out;
  for (const std::byte b : bytes) {
    out += kDigits[std::to_integer<unsigned>(b) >> 4];
    out += kDigits[std::to_integer<unsigned>(b) & 0xf];
  }
  return out;
}

// Golden messages built independently, by a Python script that packs each
// field with struct from the ITCH 5.0 specification's layouts.
constexpr std::uint64_t k0930 = 34'200'000'000'000; // 09:30:00.000000000
const std::string kSystemEvent = "53000000000d18c2e280004f";
const std::string kAdd =
    "41000100021f1aced9f00000000000000003e942000000644141504c202020200016ed24";
const std::string kAddMpid = "46000100021f1aced9f00100000000000003ea530000012c4"
                             "141504c202020200016ef184d53434f";
const std::string kExecuted =
    "45000100021f1aced9f00200000000000003e90000002800000000006acfc1";
const std::string kExecutedPrice =
    "43000100021f1aced9f00300000000000003e90000000a00000000006acfc2590016ecc0";
const std::string kCancel = "58000100021f1aced9f00400000000000003ea00000064";
const std::string kDelete = "44000100021f1aced9f00500000000000003ea";
const std::string kReplace =
    "55000100021f1aced9f00600000000000003e900000000000003eb000000320016ed88";
const std::string kTrade = "50000100021f1aced9f00700000000000000004200000019414"
                           "1504c202020200016edec00000000006acfc3";
const std::string kCross = "51000100021f1aced9f00800000000000013884141504c20202"
                           "0200016ed2400000000006acfc44f";
const std::string kBroken = "42000100021f1aced9f00900000000006acfc3";
const std::string kAction =
    "48000100021f1aced9f00a4141504c20202020542020202020";
const std::string kDirectory = "52000100000d18c2e280014141504c20202020514e00000"
                               "0644e435a20504e4e314e000000004e";

constexpr Header at(std::uint64_t ns) { return {0, 1, 2, ns}; }

template <class Message> std::string encoded(const Message &m) {
  std::array<std::byte, 64> buffer{};
  return to_hex(std::span<const std::byte>(buffer.data(), encode(m, buffer)));
}

TEST(Itch, EncodesEveryOrderMessageToTheGoldenBytes) {
  EXPECT_EQ(encoded(SystemEvent{{0, 0, 0, 14'400'000'000'000}, 'O'}),
            kSystemEvent);
  EXPECT_EQ(
      encoded(AddOrder{at(k0930), 1001, 'B', 100, alpha<8>("AAPL"), 1'502'500}),
      kAdd);
  AddOrder mpid{at(k0930 + 1),   1002, 'S', 300, alpha<8>("AAPL"), 1'503'000,
                alpha<4>("MSCO")};
  mpid.header.type = 'F';
  EXPECT_EQ(encoded(mpid), kAddMpid);
  EXPECT_EQ(encoded(OrderExecuted{at(k0930 + 2), 1001, 40, 7'000'001}),
            kExecuted);
  EXPECT_EQ(encoded(OrderExecutedWithPrice{at(k0930 + 3), 1001, 10, 7'000'002,
                                           'Y', 1'502'400}),
            kExecutedPrice);
  EXPECT_EQ(encoded(OrderCancel{at(k0930 + 4), 1002, 100}), kCancel);
  EXPECT_EQ(encoded(OrderDelete{at(k0930 + 5), 1002}), kDelete);
  EXPECT_EQ(encoded(OrderReplace{at(k0930 + 6), 1001, 1003, 50, 1'502'600}),
            kReplace);
  EXPECT_EQ(encoded(Trade{at(k0930 + 7), 0, 'B', 25, alpha<8>("AAPL"),
                          1'502'700, 7'000'003}),
            kTrade);
  EXPECT_EQ(encoded(CrossTrade{at(k0930 + 8), 5000, alpha<8>("AAPL"), 1'502'500,
                               7'000'004, 'O'}),
            kCross);
  EXPECT_EQ(encoded(BrokenTrade{at(k0930 + 9), 7'000'003}), kBroken);
  EXPECT_EQ(encoded(TradingAction{at(k0930 + 10), alpha<8>("AAPL"), 'T', ' ',
                                  alpha<4>("")}),
            kAction);
  StockDirectory dir{{0, 1, 0, 14'400'000'000'001},
                     alpha<8>("AAPL"),
                     'Q',
                     'N',
                     100,
                     'N',
                     'C',
                     alpha<2>("Z"),
                     'P',
                     'N',
                     'N',
                     '1',
                     'N',
                     0,
                     'N'};
  EXPECT_EQ(encoded(dir), kDirectory);
}

// Records what decode() delivered.
struct Recorder {
  std::vector<AddOrder> adds;
  std::vector<OrderExecuted> executed;
  std::vector<OrderExecutedWithPrice> executed_price;
  std::vector<OrderCancel> cancels;
  std::vector<OrderDelete> deletes;
  std::vector<OrderReplace> replaces;
  std::vector<Trade> trades;
  std::vector<StockDirectory> directory;
  void on(const AddOrder &m) { adds.push_back(m); }
  void on(const OrderExecuted &m) { executed.push_back(m); }
  void on(const OrderExecutedWithPrice &m) { executed_price.push_back(m); }
  void on(const OrderCancel &m) { cancels.push_back(m); }
  void on(const OrderDelete &m) { deletes.push_back(m); }
  void on(const OrderReplace &m) { replaces.push_back(m); }
  void on(const Trade &m) { trades.push_back(m); }
  void on(const StockDirectory &m) { directory.push_back(m); }
};

TEST(Itch, AHandlerOnlySeesTheMessagesItAsksFor) {
  struct OnlyDeletes {
    int deletes = 0;
    void on(const OrderDelete &) { ++deletes; }
  } h;
  EXPECT_EQ(decode(from_hex(kAdd), h), Decoded::skipped);
  EXPECT_EQ(decode(from_hex(kDelete), h), Decoded::handled);
  // valid, just not wanted
  EXPECT_EQ(decode(from_hex(kSystemEvent), h), Decoded::skipped);
  EXPECT_EQ(h.deletes, 1);
}

TEST(Itch, RejectsUnknownTypesAndWrongLengths) {
  Recorder r;
  auto add = from_hex(kAdd);
  EXPECT_EQ(decode(std::span<const std::byte>(add).first(35), r),
            Decoded::bad_length);
  add.push_back(std::byte{0});
  EXPECT_EQ(decode(add, r), Decoded::bad_length);
  add[0] = std::byte{'Z'};
  EXPECT_EQ(decode(add, r), Decoded::unknown_type);
  EXPECT_EQ(decode(std::span<const std::byte>{}, r), Decoded::bad_length);
  EXPECT_TRUE(r.adds.empty());
}

TEST(Itch, EncodeRefusesABufferThatIsTooSmall) {
  std::array<std::byte, 35> small{};
  EXPECT_EQ(encode(AddOrder{}, small), 0u);
  EXPECT_EQ(encode(OrderDelete{}, small), 19u);
}

TEST(Itch, EncodeRefusesFieldsOutsideItchsRange) {
  std::array<std::byte, 64> buf{};
  AddOrder m{
      {0, 1, 0, kNanosPerDay - 1}, 1, 'B', 100, alpha<8>("AAPL"), kMaxPrice};
  // The last nanosecond of the day, the highest price
  EXPECT_EQ(encode(m, buf), 36u);
  m.price = kMaxPrice + 1;
  EXPECT_EQ(encode(m, buf), 0u);
  m.price = 100;
  // not a time of day: it would be cut to 48 bits
  m.header.timestamp = kNanosPerDay;
  EXPECT_EQ(encode(m, buf), 0u);
  EXPECT_EQ(encode(OrderReplace{{0, 1, 0, 5}, 1, 2, 10, kMaxPrice + 1}, buf),
            0u);
}

TEST(Itch, ElapsedSinceATimestampSurvivesMidnight) {
  // 2026-10-04 00:00:00 UTC, ns since the epoch
  constexpr std::int64_t midnight = 1'791'072'000'000'000'000;
  constexpr std::int64_t noon = midnight + 43'200'000'000'000;
  static_assert(elapsed_since(43'200'000'000'000, noon + 1'500) == 1'500);
  // a clock slightly behind the publisher's
  EXPECT_EQ(elapsed_since(43'200'000'000'001, noon), -1);
  // 23:59:59.9999999 to 00:00:00.0000001
  EXPECT_EQ(elapsed_since(kNanosPerDay - 100, midnight + 100), 200);
  // and the other way round
  EXPECT_EQ(elapsed_since(100, midnight - 100), -200);
  EXPECT_EQ(elapsed_since(0, midnight), 0);
}

TEST(Itch, EveryTypeOfTheSpecDecodesOrIsSkippedAtItsLength) {
  Recorder r;
  for (const char type : std::string_view("SRHYLVWKJhAFECXDUPQBINO")) {
    std::vector<std::byte> m(message_length(type), std::byte{0});
    ASSERT_GT(m.size(), 0u) << type;
    m[0] = static_cast<std::byte>(type);
    const Decoded d = decode(m, r);
    EXPECT_TRUE(d == Decoded::handled || d == Decoded::skipped) << type;
  }
}

TEST(Itch, RandomBytesNeverReadOutOfBounds) {
  // Run under the asan preset: any read past the span is a crash there.
  std::mt19937_64 rng(42);
  Recorder r;
  std::vector<std::byte> m;
  for (int i = 0; i < 100'000; ++i) {
    m.resize(rng() % 64);
    for (auto &b : m) {
      b = static_cast<std::byte>(rng());
    }

    if (!m.empty() && rng() % 2 == 0) {
      m[0] = static_cast<std::byte>("AFEXDUPCR"[rng() % 9]);
    }

    (void)decode(m, r);
  }
  SUCCEED();
}

// decode() and encode() also run at compile time.
constexpr bool round_trips_at_compile_time() {
  std::array<std::byte, 64> buffer{};
  const std::size_t n =
      encode(OrderReplace{{0, 7, 0, 123}, 11, 12, 300, 4'000'000}, buffer);
  struct H {
    OrderReplace got{};
    constexpr void on(const OrderReplace &m) { got = m; }
  } h;
  return decode(std::span<const std::byte>(buffer.data(), n), h) ==
             Decoded::handled &&
         h.got.new_ref == 12 && h.got.price == 4'000'000 &&
         h.got.header.locate == 7 && h.got.header.timestamp == 123;
}

static_assert(round_trips_at_compile_time());
static_assert(message_length('A') == 36 && message_length('F') == 40 &&
              message_length('Z') == 0);

} // namespace
