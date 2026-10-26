#pragma once

// SpscRing: a bounded, lock-free queue between exactly one producer thread
// and exactly one consumer thread.
//
// The workhorse of the stack's hot path: the feed handler hands decoded
// market data to the strategy through one, and every stage after it does
// the same. No locks, no system calls, no allocation after construction.
//
// How it stays fast and correct:
//   - Two counters. The producer alone writes tail_, the consumer alone
//     writes head_. They only ever increase; a slot is counter % Capacity,
//     so all Capacity slots are usable and "full" is tail - head == Capacity.
//   - Release/acquire pairs. The producer constructs the element, then
//     publishes it with a release store to tail_; the consumer's acquire
//     load of tail_ guarantees it sees the finished element. Symmetrically
//     for head_ when a slot is handed back.
//   - No false sharing. tail_ and head_ live kNoFalseSharing bytes apart,
//     so each counter's cache line is written by one core only.
//   - Cached counters. Each side keeps a private copy of the other side's
//     counter and reloads it only when the ring looks full (producer) or
//     empty (consumer), so in the common case neither side touches the other
//     side's cache line at all.
//
// Thread rules:
//  - try_push()/try_emplace() from one producer thread;
//  - front()/pop()/try_pop() from one consumer thread. Anything else is a data
//    race.

#include "hft/core/cache_line.hpp"
