#include "hft/md/book_builder.hpp"

#include <algorithm>

namespace hft::md {

struct BookBuilder::Followed {
  BookType book;
  // The best bid and offer last reported
  Bbo last;
  // 0 until the Stock Directory (or subscribe()) names it
  std::uint16_t locate = 0;
};

// Applies one decoded message to the builder
// `changed` is the book it touched
struct BookBuilder::Handler {
  BookBuilder &b;
  Followed *changed = nullptr;

  static core::Side side_of(char c) noexcept {
    return c == 'S' ? core::Side::sell : core::Side::buy;
  }

  void on(const itch::StockDirectory &m) {
    const auto it = std::find(b.symbols_.begin(), b.symbols_.end(), m.stock);
    if (it == b.symbols_.end()) {
      return;
    }
    b.subscribe(m.header.locate, itch::trimmed(m.stock));
  }

  void on(const itch::AddOrder &m) {
    Followed *f = b.followed(m.header.locate);
    if (f == nullptr) {
      return;
    }
    add(*f, m.order_ref, side_of(m.side), m.price, m.shares, m.header.locate);
  }

  void on(const itch::OrderExecuted &m) {
    take(m.header.locate, m.order_ref, m.shares);
  }
  void on(const itch::OrderExecutedWithPrice &m) {
    take(m.header.locate, m.order_ref, m.shares);
  }
  void on(const itch::OrderCancel &m) {
    take(m.header.locate, m.order_ref, m.shares);
  }

  // The live order `ref` of the book at `locate`, or nullptr (counted).
  core::Order *find(std::uint16_t locate, std::uint64_t ref) {
    const auto h = b.orders_.find(ref);
    if (h == core::OrderStore::kNoOrder) {
      ++b.stats_.unknown_order;
      return nullptr;
    }

    core::Order &o = b.orders_[h];
    if (o.instrument != locate) {
      ++b.stats_.wrong_instrument; // never touch another instrument's book
      return nullptr;
    }
    return &o;
  }

  void remove(Followed &f, const core::Order &o, std::uint32_t shares,
              bool gone) {
    if (!f.book.remove(o.side, o.price, shares, gone)) {
      ++b.stats_.book_mismatch;
    }
    changed = &f;
  }

  void on(const itch::OrderDelete &m) {
    Followed *f = b.followed(m.header.locate);
    if (f == nullptr) {
      return;
    }
    const core::Order *found = find(m.header.locate, m.order_ref);
    if (found == nullptr) {
      return;
    }
    const core::Order o = *found;
    b.orders_.erase(m.order_ref);
    remove(*f, o, o.quantity, /*gone=*/true);
  }

  void on(const itch::OrderReplace &m) {
    Followed *f = b.followed(m.header.locate);
    if (f == nullptr) {
      return;
    }
    const core::Order *found = find(m.header.locate, m.original_ref);
    if (found == nullptr) {
      return;
    }
    const core::Order o = *found;
    b.orders_.erase(m.original_ref);
    remove(*f, o, o.quantity, /*gone=*/true);
    add(*f, m.new_ref, o.side, m.price, m.shares, m.header.locate);
  }

  void add(Followed &f, std::uint64_t ref, core::Side side, std::int64_t price,
           std::uint32_t shares, std::uint16_t locate) {
    core::Order o;
    o.id = ref;
    o.price = price;
    o.quantity = shares;
    o.side = side;
    o.instrument = locate;
    const auto ins = b.orders_.insert(o);
    if (!ins.ok()) {
      ++(ins.status == core::OrderStore::Status::full
             ? b.stats_.store_full
             : b.stats_.duplicate_order);
      return;
    }
    if (!f.book.add(side, price, shares)) {
      ++b.stats_.book_full; // the order is known, but its level is beyond the
                            // book's depth
      b.orders_.erase(ref);
      return;
    }
    changed = &f;
  }

  // Executions and cancels: `shares` off a live order, which leaves the book at
  // zero.
  void take(std::uint16_t locate, std::uint64_t ref, std::uint32_t shares) {
    Followed *f = b.followed(locate);
    if (f == nullptr)
      return;
    core::Order *found = find(locate, ref);
    if (found == nullptr)
      return;
    core::Order &o = *found;
    if (shares > o.quantity) {
      ++b.stats_.over_execution;
      shares = o.quantity; // take what there is: the order is gone either way
    }
    o.quantity -= shares;
    const bool gone = o.quantity == 0;
    remove(*f, o, shares, gone);
    if (gone)
      b.orders_.erase(ref);
  }
};

BookBuilder::BookBuilder(Config config)
    : slot_of_locate_(65536, 0), orders_(config.max_orders) {
  symbols_.reserve(config.symbols.size());
  books_.reserve(config.symbols.size());
  for (const auto &s : config.symbols) {
    symbols_.push_back(itch::alpha<8>(s));
    books_.push_back(std::make_unique<Followed>());
  }
}

BookBuilder::~BookBuilder() = default;

bool BookBuilder::subscribe(std::uint16_t locate, std::string_view symbol) {
  const auto it =
      std::find(symbols_.begin(), symbols_.end(), itch::alpha<8>(symbol));
  if (it == symbols_.end() || locate == 0) {
    return false;
  }

  const auto index = static_cast<std::size_t>(it - symbols_.begin());
  Followed &f = *books_[index];
  if (f.locate != 0 && f.locate != locate) {
    // renumbered: a new day
    slot_of_locate_[f.locate] = 0;
  }

  f.locate = locate;
  slot_of_locate_[locate] = static_cast<std::uint16_t>(index + 1);
  return true;
}

BookBuilder::Followed *BookBuilder::followed(std::uint16_t locate) noexcept {
  const std::uint16_t slot = slot_of_locate_[locate];
  return slot == 0 ? nullptr : books_[slot - 1u].get();
}

bool BookBuilder::apply(std::span<const std::byte> message,
                        std::uint64_t sequence, BboUpdate &out) noexcept {
  ++stats_.messages;
  Handler h{*this};
  const itch::Decoded d = itch::decode(message, h);
  if (d == itch::Decoded::unknown_type || d == itch::Decoded::bad_length) {
    ++stats_.malformed;
    return false;
  }

  if (h.changed == nullptr) {
    return false;
  }

  ++stats_.book_changes;
  const Bbo now = h.changed->book.bbo();
  if (now.crossed_or_locked()) {
    ++stats_.crossed;
  }

  if (now == h.changed->last) {
    return false;
  }

  h.changed->last = now;
  ++stats_.bbo_changes;
  out.locate = h.changed->locate;
  out.sequence = sequence;
  out.timestamp = core::load_be48(message.data() + 5);
  out.bbo = now;
  return true;
}

const BookBuilder::BookType *
BookBuilder::book(std::uint16_t locate) const noexcept {
  const std::uint16_t slot = slot_of_locate_[locate];
  return slot == 0 ? nullptr : &books_[slot - 1u]->book;
}

std::uint16_t BookBuilder::locate_of(std::string_view symbol) const noexcept {
  const auto it =
      std::find(symbols_.begin(), symbols_.end(), itch::alpha<8>(symbol));
  return it == symbols_.end()
             ? std::uint16_t{0}
             : books_[static_cast<std::size_t>(it - symbols_.begin())]->locate;
}

void BookBuilder::clear() noexcept {
  for (auto& f : books_) {
    f->book.clear();
    f->last = Bbo{};
  }
  orders_.clear();
}

} // namespace hft::md
