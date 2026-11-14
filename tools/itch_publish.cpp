// itch_publish: a synthetic market, publoised as ITCH 5.0 over MoldUDP64 on
// two feeds.
//
//   itch_publish --group-a 239.255.7.10:47010 --group-b 239.255.7.11:47011 \
//                --rate 100000 --count 1000000 --cpu 5 --fifo 10
//
// Open loop: message i is due at start + i / rate, whenever the receivers do.
// Each pass of the loop packs the messages that are due into MoldUDP64
// packets of at most --packet-bytes and sends every packet to feed A and to
// feed B.
//
// It never holds a message back to fill a packet. The publisher checks that
// it kept its own schedule, and exits 3 if a message went out more than
// --max-late-us it was due (it measured itself) --fifo P runs it under
// SCHED_FIFO at priority P, so no other thread takes its CPU for a time slice.
//
// Faults, to test a reciever (packets are numbered from 0):
//   --drop-a N, --drop-b N   drop every Nth packet on that feed, the ones at
//                            --phase-a / --phase-b (default 0) modulo N
//   --dup-a N                send every Nth packet twice on A
//   --swap-a N               send every Nth packet on A after the next one
//   --delay-b-us U           send B's copy U microseconds after A's
// --rerequest P serves MoldUDP64 re-requests on 127.0.0.1:P from the last
// --retain messages; --linger-ms keeps serving after the end of the session.
//
// At the end it sends End of Session on both feeds and prints the digest of
// every book as its own BookBuilder holds it, the truth a receiver's books
// must match (md_feed prints the same lines).

#include <array>
#include <cstdio>
#include <exception>
#include <sstream>
#include <string>
#include <vector>

#include "args.hpp"
#include "hft/common/clock.hpp"
#include "hft/common/cpu.hpp"
#include "hft/md/book_builder.hpp"
#include "hft/md/moldudp64.hpp"
#include "hft/md/synthetic_market.hpp"
#include "hft/net/kernel_udp.hpp"
#include "hft/net/udp_socket.hpp"

