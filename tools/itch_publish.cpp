// itch_publish: a synthetic market, publoised as ITCH 5.0 over MoldUDP64 on
// two feeds.
//
//   (oneline)
//   itch_publish --group-a 239.255.7.10:47010 --group-b 239.255.7.11:47011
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

namespace {

using namespace hft;

std::vector<std::string> split_commas(const std::string &text) {
  std::vector<std::string> out;
  std::stringstream in(text);
  for (std::string item; std::getline(in, item, ',');) {
    if (!item.empty()) {
      out.push_back(item);
    }
  }
  return out;
}

class Retained {
public:
  explicit Retained(std::size_t n) : slots_(n) {}

  void put(std::uint64_t seq, std::span<const std::byte> m) {
    Slot &s = slots_[seq % slots_.size()];
    s.seq = seq;
    s.length = static_cast<std::uint8_t>(m.size());
    for (std::size_t i = 0; i < m.size(); ++i) {
      s.bytes[i] = m[i];
    }
  }

  [[nodiscard]] std::span<const std::byte> get(std::uint64_t seq) const {
    const Slot &s = slots_[seq % slots_.size()];
    return (s.seq == seq && s.length != 0)
               ? std::span<const std::byte>(s.bytes.data(), s.length)
               : std::span<const std::byte>{};
  }

private:
  struct Slot {
    std::uint64_t seq = 0;
    std::uint8_t length = 0;
    std::array<std::byte, 64> bytes{};
  };
  std::vector<Slot> slots_;
};

struct Delayed {
  std::int64_t due;
  std::vector<std::byte> bytes;
};

} // namespace

int main(int argc, char *argv[]) {
  try {
    const tools::Args args(argc, argv);
    const auto group_a =
        net::parse_group(args.text("group-a", "239.255.7.10:47010"));
    const std::string b_text = args.text("group-b", "");

    const long long rate = args.number("rate", 100'000);
    const auto count =
        static_cast<std::uint64_t>(args.number("count", 1'000'000));
    if (rate <= 0 || count == 0) {
      throw std::invalid_argument("need --rate > 0 and --count > 0");
    }

    const auto symbols =
        split_commas(args.text("symbols", "AAPL,MSFT,NVDA,AMZN"));
    const auto session =
        md::itch::alpha<10>(args.text("session", "SESSION001"));
    const auto packet_bytes =
        static_cast<std::size_t>(args.number("packet-bytes", 1400));
    const int cpu = static_cast<int>(args.number("cpu", -1));
    const int fifo = static_cast<int>(args.number("fifo", 0));
    const long long drop_a = args.number("drop-a", 0),
                    drop_b = args.number("drop-b", 0);
    const long long phase_a = args.number("phase-a", 0),
                    phase_b = args.number("phase-b", 0);
    const long long dup_a = args.number("dup-a", 0),
                    swap_a = args.number("swap-a", 0);
    const std::int64_t delay_b_ns = args.number("delay-b-us", 0) * 1000;
    const auto rerequest_port =
        static_cast<std::uint16_t>(args.number("rerequest", 0));
    const auto retain =
        static_cast<std::size_t>(args.number("retain", 1 << 18));
    const std::int64_t linger_ns = args.number("linger-ms", 0) * 1'000'000;
    const std::int64_t max_late_ns = args.number("max-late-us", 1000) * 1000;
    const std::int64_t heartbeat_ns =
        args.number("heartbeat-ms", 1000) * 1'000'000;

    std::string placement = "not pinned";
    if (cpu >= 0) {
      const auto r = pin_current_thread(cpu);
      placement = "cpu " + std::to_string(cpu) +
                  (r.ok() ? " (ok)" : " (failed: " + r.detail + ")");
    }

    if (fifo > 0) {
      const auto r = make_current_thread_realtime(fifo);
      placement += ", SCHED_FIFO " + std::to_string(fifo) +
                   (r.ok() ? " (ok)" : " (failed: " + r.detail + ")");
    }

    net::SenderOptions options;
    const std::string itf = args.text("interface", "");
    if (!itf.empty()) {
      options.interface = net::parse_ipv4(itf);
    }

    options.ttl = static_cast<int>(args.number("ttl", 0));
    net::MulticastSender feed_a(group_a, options);
    std::unique_ptr<net::MulticastSender> feed_b;
    if (!b_text.empty()) {
      feed_b = std::make_unique<net::MulticastSender>(net::parse_group(b_text),
                                                      options);
    }

    std::unique_ptr<net::UdpSocket> server;
    if (rerequest_port != 0) {
      server = std::make_unique<net::UdpSocket>(
          net::Endpoint{0x7f000001, rerequest_port});
    }

    md::SyntheticMarket market(
        {symbols, static_cast<std::uint64_t>(args.number("seed", 1))});
    md::BookBuilder truth({symbols, 1 << 20});
    Retained retained(retain);
    // FIFO: delays are constant
    std::vector<Delayed> delayed;
    delayed.reserve(1 << 14);
    std::size_t delayed_head = 0;

    std::printf(
        "itch_publish: %llu messages at %lld/s to %s:%u%s, %zu symbols, %s%s\n",
        static_cast<unsigned long long>(count), rate,
        net::ipv4_to_string(group_a.group).c_str(), group_a.port,
        feed_b ? (" and " + b_text).c_str() : "", symbols.size(),
        placement.c_str(),
        server
            ? (", re-requests on 127.0.0.1:" + std::to_string(rerequest_port))
                  .c_str()
            : "");
    std::fflush(stdout);

    md::mold::PacketBuilder builder(packet_bytes);
    std::uint64_t next_seq = 1, packet_index = 0, sent_a = 0, sent_b = 0,
                  dropped_a = 0, dropped_b = 0;
    std::uint64_t answered = 0, unanswerable = 0, refused = 0;
    std::int64_t most_late = 0, last_send = 0;
    std::vector<std::byte> swapped; // an A packet held back by --swap-a
    bool open_packet = false;       // messages added since the last flush
    std::array<std::byte, 64> m{};
    md::BboUpdate ignored;

    const auto send_a = [&](std::span<const std::byte> p) {
      if (!feed_a.send(p)) {
        ++refused;
      }
      ++sent_a;
    };

    const auto send_b = [&](std::span<const std::byte> p) {
      if (!feed_b->send(p)) {
        ++refused;
      }
      ++sent_b;
    };

    const auto flush = [&](std::int64_t now) {
      open_packet = false;
      const auto p = builder.finish();
      const auto i = static_cast<long long>(packet_index++);
      next_seq = builder.next_sequence();
      last_send = now;
      if (drop_a > 0 && i % drop_a == phase_a) {
        ++dropped_a;
      } else if (swap_a > 0 && i % swap_a == 0 && swapped.empty()) {
        swapped.assign(p.begin(), p.end());
      } else {
        send_a(p);
        if (dup_a > 0 && i % dup_a == 0) {
          send_a(p);
        }
        if (!swapped.empty()) {
          send_a(swapped);
          swapped.clear();
        }
      }
      if (!feed_b) {
        return;
      }
      if (drop_b > 0 && i % drop_b == phase_b) {
        ++dropped_b;
      } else if (delay_b_ns > 0) {
        delayed.push_back(
            {now + delay_b_ns, std::vector<std::byte>(p.begin(), p.end())});
      } else {
        send_b(p);
      }
    };

    const auto serve = [&] {
      std::array<std::byte, 64> req{};
      while (const auto got = server->receive(req)) {
        if (got->size != md::mold::kHeaderSize) {
          continue;
        }

        const auto h = md::mold::read_header(
            std::span<const std::byte, md::mold::kHeaderSize>(req.data(), 20));
        if (h.session != session || retained.get(h.sequence).empty()) {
          ++unanswerable;
          continue;
        }

        md::mold::PacketBuilder answer(packet_bytes);
        answer.begin(session, h.sequence);
        for (std::uint64_t s = h.sequence; s < h.sequence + h.count; ++s) {
          const auto msg = retained.get(s);
          if (msg.empty() || !answer.add(msg)) {
            break;
          }
          server->send_to(got->from, answer.finish());
          ++answered;
        }
      }
    };

    const std::int64_t start = steady_ns();
    last_send = start;
    const auto due = [&](std::uint64_t i) {
      return start +
             static_cast<std::int64_t>(i * 1'000'000'000ULL /
                                       static_cast<unsigned long long>(rate));
    };
    std::uint64_t made = 0;
    while (made < count || delayed_head < delayed.size()) {
      const std::int64_t now = steady_ns();
      for (int burst = 0; burst < 256 && made < count && due(made) <= now;
           ++burst, ++made) {
        if (!open_packet) {
          builder.begin(session, next_seq);
        }

        open_packet = true;
        const std::size_t n =
            market.next(m, static_cast<std::uint64_t>(realtime_ns()) %
                               md::itch::kNanosPerDay);
        const std::span<const std::byte> msg(m.data(), n);
        const std::uint64_t seq = builder.next_sequence();
        if (!builder.add(msg)) {
          flush(now);
          builder.begin(session, next_seq);
          builder.add(msg);
          open_packet = true;
        }
        retained.put(seq, msg);
        truth.apply(msg, seq, ignored);
        most_late = std::max(most_late, steady_ns() - due(made));
      }

      if (open_packet) {
        // latency first: never hold a message back
        flush(now);
      }

      while (delayed_head < delayed.size() &&
             delayed[delayed_head].due <= now) {
        send_b(delayed[delayed_head++].bytes);
      }

      if (server) {
        serve();
      }

      if (now - last_send >= heartbeat_ns) {
        const auto hb = md::mold::heartbeat(session, next_seq);
        send_a(hb);
        if (feed_b) {
          send_b(hb);
        }
        last_send = now;
      }
    }

    if (!swapped.empty()) {
      send_a(swapped);
    }
    const auto end =
        md::mold::heartbeat(session, next_seq, /*end_of_session=*/true);
    for (int i = 0; i < 3; ++i) { // three copies: the end must not be lost
      send_a(end);
      if (feed_b) {
        send_b(end);
      }
    }

    const std::int64_t linger_until = steady_ns() + linger_ns;
    while (server && steady_ns() < linger_until) {
      serve();
    }

    const double seconds = static_cast<double>(steady_ns() - start) / 1e9;
    std::printf("itch_publish: %llu messages in %llu packets in %.2f s; A sent "
                "%llu (dropped %llu), B sent %llu "
                "(dropped %llu); refused %llu; re-requests answered %llu, "
                "unanswerable %llu; latest message %.1f us "
                "after it was due\n",
                static_cast<unsigned long long>(count),
                static_cast<unsigned long long>(packet_index), seconds,
                static_cast<unsigned long long>(sent_a),
                static_cast<unsigned long long>(dropped_a),
                static_cast<unsigned long long>(sent_b),
                static_cast<unsigned long long>(dropped_b),
                static_cast<unsigned long long>(refused),
                static_cast<unsigned long long>(answered),
                static_cast<unsigned long long>(unanswerable),
                static_cast<double>(most_late) / 1000.0);
    for (const auto &s : symbols) {
      const auto *book = truth.book(truth.locate_of(s));
      std::printf("book %s %016llx\n", s.c_str(),
                  static_cast<unsigned long long>(book ? book->digest() : 0));
    }
    std::fflush(stdout);

    if (most_late > max_late_ns) {
      std::printf("itch_publish: NOT ON SCHEDULE: a message went out %.0f us "
                  "late (limit %.0f us)\n",
                  static_cast<double>(most_late) / 1000.0,
                  static_cast<double>(max_late_ns) / 1000.0);
      return 3;
    }

    return 0;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "itch_publish: %s\n", e.what());
    return 2;
  }
}
