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

