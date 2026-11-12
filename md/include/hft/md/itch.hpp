#pragma once

// ITCH 5.0: Nasdaq TotalView's binary market-data protocol.
//
// A feed is a sequence of messages. Each is a type letter followed by fields
// at fixed offsets: big-endians integers, ASCII left justified and padded with
// spaces, prices as integers with 4 implied decimals (Price(4): 150250 is
// 150.25), and timestamps as 48-bit nanoseconds since midnight. Every message
// starts the same way:
//
//   offset 0 type       1 byte   'A' Add Order, 'E' Order Executed, ...
//          1 locate     2 bytes  the instrument: an index assigned each day
//          3 tracking   2 bytes  Nasdaq internal
//          5 timestamp  6 bytes  nanoseconds since midnight
//
// Each type has one fixed length, so a message whose length (from MoldUPD64)
// disagrees with its type is malformed. decode() reads a message in place and
// calls the handler's on(...) overload for its type: a handler implements only
// the messages it needs, and the other are skipped without being parsed.
// encode() writes a message into a caller's buffer, for the publisher and the
// tests. Nothing allocates, and both work in constant expressions.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "hft/core/byte_reader.hpp"

namespace hft::md::itch {

template <std::size_t N> using Alpha = std::array<char, N>;
using Symbol = Alpha<8>; // stock symbol, space padded
using Mpid = Alpha<4>;   // market participant

// "AAPL" -> {'A','A','P','L',' ',' ',' ',' '}; longer text is cut to N.
template <std::size_t N>
constexpr Alpha<N> alpha(std::string_view text) noexcept {
  Alpha<N> out{};
  out.fill(' ');
  for (std::size_t i = 0; i < N && i < text.size(); ++i) {
    out[i] = text[i];
  }
  return out;
}

// The text without its padding: "AAPL    " -> "AAPL".
template <std::size_t N>
constexpr std::string_view trimmed(const Alpha<N> &a) noexcept {
  std::size_t n = N;
  while (n > 0 && a[n - 1] == ' ') {
    --n;
  }
  return {a.data(), n};
}

// Price(4) is 1/10000 of a dollar: the tick the stack's book use.
inline constexpr std::int64_t kPriceScale = 10'000;
// The largest Price(4) ITCH carries: $200,000.0000 (the specs Data Types).
inline constexpr std::uint32_t kMaxPrice = 2'000'000'000;
// Timestamps are nanoseconds since midnight: alway below one day, so 48-bit.
inline constexpr std::uint64_t kNanosPerDay = 86'400'000'000'000;

[[nodiscard]] constexpr std::int64_t
elapsed_since(std::uint64_t timestamp, std::int64_t realtime_ns) noexcept {
  constexpr auto kDay = static_cast<std::int64_t>(kNanosPerDay);
  std::int64_t d = realtime_ns % kDay - static_cast<std::int64_t>(timestamp);
  if (d < -kDay / 2) {
    d += kDay;
  }
  if (d >= kDay / 2) {
    d -= kDay;
  }
  return d;
}

struct Header {
  char type = 0;
  std::uint16_t locate = 0;
  std::uint16_t tracking = 0;
  std::uint64_t timestamp = 0; // ns since midnight
};

// 'S': start and end of the day, of system hours, of market hours.
struct SystemEvent {
  Header header{'S'};
  // 'O' start of messages, 'S', 'Q', 'M', 'E', 'C' end of messages
  char event_code = ' ';
};

// 'R': an instrument of the day, and the locate code it will use.
struct StockDirectory {
  Header header{'R'};
  Symbol stock = alpha<8>("");
  char market_category = ' ';
  char financial_status = ' ';
  std::uint32_t round_lot_size = 0;
  char round_lots_only = ' ';
  char issue_classification = ' ';
  Alpha<2> issue_subtype = alpha<2>("");
  char authenticity = ' ';
  char short_sale_threshold = ' ';
  char ipo_flag = ' ';
  char luld_tier = ' ';
  char etp_flag = ' ';
  std::uint32_t etp_leverage = 0;
  char inverse = ' ';
};

// 'H': halted, paused, quotation only, trading.
struct TradingAction {
  Header header{'H'};
  Symbol stock = alpha<8>("");
  // 'H' halted, 'P' paused, 'Q' quotation only, 'T' trading
  char trading_state = ' ';
  char reserved = ' ';
  Alpha<4> reason = alpha<4>("");
};

// 'A' (no attribution) or 'F' (with the participant's MPID): a new order on the
// book.
struct AddOrder {
  Header header{'A'};
  std::uint64_t order_ref = 0;
  char side = 'B'; // 'B' buy, 'S' sell
  std::uint32_t shares = 0;
  Symbol stock = alpha<8>("");
  std::uint32_t price = 0;         // Price(4)
  Mpid attribution = alpha<4>(""); // 'F' only
};

// 'E': part or all of an order traded, at its displayed price.
struct OrderExecuted {
  Header header{'E'};
  std::uint64_t order_ref = 0;
  std::uint32_t shares = 0;
  std::uint64_t match = 0;
};

// 'C': part or all of an order traded, at a different price.
struct OrderExecutedWithPrice {
  Header header{'C'};
  std::uint64_t order_ref = 0;
  std::uint32_t shares = 0;
  std::uint64_t match = 0;
  char printable = 'Y';
  std::uint32_t price = 0; // Price(4), the execution price
};

// 'X': shares removed from an order, which stays on the book.
struct OrderCancel {
  Header header{'X'};
  std::uint64_t order_ref = 0;
  std::uint32_t shares = 0;
};

// 'D': an order removed from the book.
struct OrderDelete {
  Header header{'D'};
  std::uint64_t order_ref = 0;
};

// 'U': an order replaced by a new one, with a new reference, size and price.
struct OrderReplace {
  Header header{'U'};
  std::uint64_t original_ref = 0;
  std::uint64_t new_ref = 0;
  std::uint32_t shares = 0;
  std::uint32_t price = 0; // Price(4)
};

// 'P': a trade against a hidden order: never on the displayed book.
struct Trade {
  Header header{'P'};
  std::uint64_t order_ref = 0; // zero since 2010
  char side = 'B';
  std::uint32_t shares = 0;
  Symbol stock = alpha<8>("");
  std::uint32_t price = 0;
  std::uint64_t match = 0;
};

// 'Q': the bulk print of an opening, closing or halt cross.
struct CrossTrade {
  Header header{'Q'};
  std::uint64_t shares = 0;
  Symbol stock = alpha<8>("");
  std::uint32_t price = 0;
  std::uint64_t match = 0;
  char cross_type = ' ';
};

// 'B': a trade reported earlier is broken (cancelled).
struct BrokenTrade {
  Header header{'B'};
  std::uint64_t match = 0;
};

// The length of every ITCH 5.0 message type, and 0 for a type that is not one.
[[nodiscard]] constexpr std::size_t message_length(char type) noexcept {
  switch (type) {
  case 'S':
    return 12; // system event
  case 'R':
    return 39; // stock directory
  case 'H':
    return 25; // trading action
  case 'Y':
    return 20; // Reg SHO restriction
  case 'L':
    return 26; // market participant position
  case 'V':
    return 35; // MWCB decline level
  case 'W':
    return 12; // MWCB status
  case 'K':
    return 28; // IPO quoting period
  case 'J':
    return 35; // LULD auction collar
  case 'h':
    return 21; // operational halt
  case 'A':
    return 36; // add order
  case 'F':
    return 40; // add order with MPID
  case 'E':
    return 31; // order executed
  case 'C':
    return 36; // order executed with price
  case 'X':
    return 23; // order cancel
  case 'D':
    return 19; // order delete
  case 'U':
    return 35; // order replace
  case 'P':
    return 44; // trade (non-cross)
  case 'Q':
    return 40; // cross trade
  case 'B':
    return 19; // broken trade
  case 'I':
    return 50; // net order imbalance indicator
  case 'N':
    return 20; // retail price improvement
  case 'O':
    return 48; // direct listing with capital raise
  default:
    return 0;
  }
}

enum class Decoded : std::uint8_t {
  handled,      // a valid message, passed to the handler
  skipped,      // a valid message the handler has no on() for
  unknown_type, // not an ITCH 5.0 message type
  bad_length,   // the length does not match the type
};

namespace detail {

using core::load_be16;
using core::load_be32;
using core::load_be48;
using core::load_be64;

constexpr char ch(const std::byte *p) noexcept { return static_cast<char>(*p); }

template <std::size_t N>
constexpr Alpha<N> alpha_at(const std::byte *p) noexcept {
  Alpha<N> out{};
  for (std::size_t i = 0; i < N; ++i) {
    out[i] = static_cast<char>(p[i]);
  }
  return out;
}

constexpr Header header_at(const std::byte *p) noexcept {
  return {ch(p), load_be16(p + 1), load_be16(p + 3), load_be48(p + 5)};
}

template <class Handler, class Message>
constexpr Decoded deliver(Handler &h, const Message &m) {
  h.on(m);
  return Decoded::handled;
}

} // namespace detail

// Decodes one message in place and calls h.on(message) if the handler has an
// overload for its type. The span must be exactly one message.
template <class Handler>
constexpr Decoded decode(std::span<const std::byte> m, Handler &h) {
  using namespace detail;
  if (m.empty()) {
    return Decoded::bad_length;
  }
  const char type = ch(m.data());
  const std::size_t length = message_length(type);
  if (length == 0) {
    return Decoded::unknown_type;
  }
  if (m.size() != length) {
    return Decoded::bad_length;
  }
  const std::byte *p = m.data();

  switch (type) {
  case 'S':
    if constexpr (requires(Handler &hh, const SystemEvent &x) { hh.on(x); }) {
      return deliver(h, SystemEvent{header_at(p), ch(p + 11)});
    }
    break;
  case 'R':
    if constexpr (requires(Handler &hh, const StockDirectory &x) {
                    hh.on(x);
                  }) {
      return deliver(
          h, StockDirectory{header_at(p), alpha_at<8>(p + 11), ch(p + 19),
                            ch(p + 20), load_be32(p + 21), ch(p + 25),
                            ch(p + 26), alpha_at<2>(p + 27), ch(p + 29),
                            ch(p + 30), ch(p + 31), ch(p + 32), ch(p + 33),
                            load_be32(p + 34), ch(p + 38)});
    }
    break;
  case 'H':
    if constexpr (requires(Handler &hh, const TradingAction &x) { hh.on(x); }) {
      return deliver(h, TradingAction{header_at(p), alpha_at<8>(p + 11),
                                      ch(p + 19), ch(p + 20),
                                      alpha_at<4>(p + 21)});
    }
    break;
  case 'A':
  case 'F':
    if constexpr (requires(Handler &hh, const AddOrder &x) { hh.on(x); }) {
      return deliver(
          h, AddOrder{header_at(p), load_be64(p + 11), ch(p + 19),
                      load_be32(p + 20), alpha_at<8>(p + 24), load_be32(p + 32),
                      type == 'F' ? alpha_at<4>(p + 36) : alpha<4>("")});
    }
    break;
  case 'E':
    if constexpr (requires(Handler &hh, const OrderExecuted &x) { hh.on(x); }) {
      return deliver(h, OrderExecuted{header_at(p), load_be64(p + 11),
                                      load_be32(p + 19), load_be64(p + 23)});
    }
    break;
  case 'C':
    if constexpr (requires(Handler &hh, const OrderExecutedWithPrice &x) {
                    hh.on(x);
                  }) {
      return deliver(h, OrderExecutedWithPrice{
                            header_at(p), load_be64(p + 11), load_be32(p + 19),
                            load_be64(p + 23), ch(p + 31), load_be32(p + 32)});
    }
    break;
  case 'X':
    if constexpr (requires(Handler &hh, const OrderCancel &x) { hh.on(x); }) {
      return deliver(
          h, OrderCancel{header_at(p), load_be64(p + 11), load_be32(p + 19)});
    }
    break;
  case 'D':
    if constexpr (requires(Handler &hh, const OrderDelete &x) { hh.on(x); }) {
      return deliver(h, OrderDelete{header_at(p), load_be64(p + 11)});
    }
    break;
  case 'U':
    if constexpr (requires(Handler &hh, const OrderReplace &x) { hh.on(x); }) {
      return deliver(h, OrderReplace{header_at(p), load_be64(p + 11),
                                     load_be64(p + 19), load_be32(p + 27),
                                     load_be32(p + 31)});
    }
    break;
  case 'P':
    if constexpr (requires(Handler &hh, const Trade &x) { hh.on(x); }) {
      return deliver(h, Trade{header_at(p), load_be64(p + 11), ch(p + 19),
                              load_be32(p + 20), alpha_at<8>(p + 24),
                              load_be32(p + 32), load_be64(p + 36)});
    }
    break;
  case 'Q':
    if constexpr (requires(Handler &hh, const CrossTrade &x) { hh.on(x); }) {
      return deliver(h, CrossTrade{header_at(p), load_be64(p + 11),
                                   alpha_at<8>(p + 19), load_be32(p + 27),
                                   load_be64(p + 31), ch(p + 39)});
    }
    break;
  case 'B':
    if constexpr (requires(Handler &hh, const BrokenTrade &x) { hh.on(x); }) {
      return deliver(h, BrokenTrade{header_at(p), load_be64(p + 11)});
    }
    break;
  default:
    break;
  }
  return Decoded::skipped;
}

// Encoding ----

namespace detail {

template <std::size_t N>
constexpr void store_be(std::byte *p, std::uint64_t v) noexcept {
  for (std::size_t i = 0; i < N; ++i) {
    p[i] = static_cast<std::byte>(v >> (8 * (N - 1 - i)));
  }
}

template <std::size_t N>
constexpr void store_alpha(std::byte *p, const Alpha<N> &a) noexcept {
  for (std::size_t i = 0; i < N; ++i) {
    p[i] = static_cast<std::byte>(a[i]);
  }
}

constexpr void store_header(std::byte *p, const Header &h, char type) noexcept {
  p[0] = static_cast<std::byte>(type);
  store_be<2>(p + 1, h.locate);
  store_be<2>(p + 3, h.tracking);
  store_be<6>(p + 5, h.timestamp);
}

// The buffer for a message of `type`, or nullptr when out is too small or
// the timestamp is not a time of day (it would not fit its 48 bits).
constexpr std::byte *room(std::span<std::byte> out, char type,
                          const Header &h) noexcept {
  return out.size() >= message_length(type) && h.timestamp < kNanosPerDay
             ? out.data()
             : nullptr;
}

constexpr bool price_ok(std::uint32_t price) noexcept {
  return price <= kMaxPrice;
}

} // namespace detail

// Each encode() writes one message at the start of `out` and returns its
// length, or 0 (writing nothing) when `out` is too small or a field is out of
// ITCH's range: a timestamp of a day or more, a price above kMaxPrice. The
// type letter comes from the struct, except that AddOrder is 'A' or 'F' by
// its header.

constexpr std::size_t encode(const SystemEvent &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  std::byte *p = room(out, 'S', m.header);
  if (p == nullptr) {
    return 0;
  }

  store_header(p, m.header, 'S');
  p[11] = static_cast<std::byte>(m.event_code);
  return 12;
}

constexpr std::size_t encode(const StockDirectory &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  std::byte *p = room(out, 'R', m.header);
  if (p == nullptr) {
    return 0;
  }

  store_header(p, m.header, 'R');
  store_alpha(p + 11, m.stock);
  p[19] = static_cast<std::byte>(m.market_category);
  p[20] = static_cast<std::byte>(m.financial_status);
  store_be<4>(p + 21, m.round_lot_size);
  p[25] = static_cast<std::byte>(m.round_lots_only);
  p[26] = static_cast<std::byte>(m.issue_classification);
  store_alpha(p + 27, m.issue_subtype);
  p[29] = static_cast<std::byte>(m.authenticity);
  p[30] = static_cast<std::byte>(m.short_sale_threshold);
  p[31] = static_cast<std::byte>(m.ipo_flag);
  p[32] = static_cast<std::byte>(m.luld_tier);
  p[33] = static_cast<std::byte>(m.etp_flag);
  store_be<4>(p + 34, m.etp_leverage);
  p[38] = static_cast<std::byte>(m.inverse);
  return 39;
}

constexpr std::size_t encode(const TradingAction &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  std::byte *p = room(out, 'H', m.header);
  if (p == nullptr) {
    return 0;
  }

  store_header(p, m.header, 'H');
  store_alpha(p + 11, m.stock);
  p[19] = static_cast<std::byte>(m.trading_state);
  p[20] = static_cast<std::byte>(m.reserved);
  store_alpha(p + 21, m.reason);
  return 25;
}

constexpr std::size_t encode(const AddOrder &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  if (!price_ok(m.price)) {
    return 0;
  }

  const char type = m.header.type == 'F' ? 'F' : 'A';
  std::byte *p = room(out, type, m.header);
  if (p == nullptr) {
    return 0;
  }

  store_header(p, m.header, type);
  store_be<8>(p + 11, m.order_ref);
  p[19] = static_cast<std::byte>(m.side);
  store_be<4>(p + 20, m.shares);
  store_alpha(p + 24, m.stock);
  store_be<4>(p + 32, m.price);
  if (type == 'F') {
    store_alpha(p + 36, m.attribution);
  }

  return message_length(type);
}

constexpr std::size_t encode(const OrderExecuted &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  std::byte *p = room(out, 'E', m.header);
  if (p == nullptr) {
    return 0;
  }

  store_header(p, m.header, 'E');
  store_be<8>(p + 11, m.order_ref);
  store_be<4>(p + 19, m.shares);
  store_be<8>(p + 23, m.match);
  return 31;
}

constexpr std::size_t encode(const OrderExecutedWithPrice &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  if (!price_ok(m.price)) {
    return 0;
  }

  std::byte *p = room(out, 'C', m.header);
  if (p == nullptr) {
    return 0;
  }
  store_header(p, m.header, 'C');
  store_be<8>(p + 11, m.order_ref);
  store_be<4>(p + 19, m.shares);
  store_be<8>(p + 23, m.match);
  p[31] = static_cast<std::byte>(m.printable);
  store_be<4>(p + 32, m.price);
  return 36;
}

constexpr std::size_t encode(const OrderCancel &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  std::byte *p = room(out, 'X', m.header);
  if (p == nullptr) {
    return 0;
  }

  store_header(p, m.header, 'X');
  store_be<8>(p + 11, m.order_ref);
  store_be<4>(p + 19, m.shares);
  return 23;
}

constexpr std::size_t encode(const OrderDelete &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  std::byte *p = room(out, 'D', m.header);
  if (p == nullptr) {
    return 0;
  }
  store_header(p, m.header, 'D');
  store_be<8>(p + 11, m.order_ref);
  return 19;
}

constexpr std::size_t encode(const OrderReplace &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  if (!price_ok(m.price)) {
    return 0;
  }
  std::byte *p = room(out, 'U', m.header);
  if (p == nullptr) {
    return 0;
  }
  store_header(p, m.header, 'U');
  store_be<8>(p + 11, m.original_ref);
  store_be<8>(p + 19, m.new_ref);
  store_be<4>(p + 27, m.shares);
  store_be<4>(p + 31, m.price);
  return 35;
}

constexpr std::size_t encode(const Trade &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  if (!price_ok(m.price))
    return 0;
  std::byte *p = room(out, 'P', m.header);
  if (p == nullptr) {
    return 0;
  }
  store_header(p, m.header, 'P');
  store_be<8>(p + 11, m.order_ref);
  p[19] = static_cast<std::byte>(m.side);
  store_be<4>(p + 20, m.shares);
  store_alpha(p + 24, m.stock);
  store_be<4>(p + 32, m.price);
  store_be<8>(p + 36, m.match);
  return 44;
}

constexpr std::size_t encode(const CrossTrade &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  if (!price_ok(m.price)) {
    return 0;
  }

  std::byte *p = room(out, 'Q', m.header);
  if (p == nullptr) {
    return 0;
  }
  store_header(p, m.header, 'Q');
  store_be<8>(p + 11, m.shares);
  store_alpha(p + 19, m.stock);
  store_be<4>(p + 27, m.price);
  store_be<8>(p + 31, m.match);
  p[39] = static_cast<std::byte>(m.cross_type);
  return 40;
}

constexpr std::size_t encode(const BrokenTrade &m,
                             std::span<std::byte> out) noexcept {
  using namespace detail;
  std::byte *p = room(out, 'B', m.header);
  if (p == nullptr) {
    return 0;
  }
  store_header(p, m.header, 'B');
  store_be<8>(p + 11, m.match);
  return 19;
}

} // namespace hft::md::itch
