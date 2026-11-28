#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "args.hpp"
#include "hft/common/clock.hpp"
#include "hft/common/cpu.hpp"
#include "hft/common/latency.hpp"
#include "hft/core/byte_reader.hpp"
#include "hft/md/feed_handler.hpp"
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

void row(const char *label, const LatencySummary &s, const char *unit) {
  if (s.count == 0) {
    std::printf("  %-22s (no samples)\n", label);
    return;
  }

  const auto us = [](std::int64_t ns) {
    return static_cast<double>(ns) / 1000.0;
  };
  std::printf(
      "  %-22s p50 %8.2f  p99 %8.2f  p99.9 %8.2f  max %9.2f us  (%zu %s)\n",
      label, us(s.p50), us(s.p99), us(s.p999), us(s.max), s.count, unit);
}

std::optional<std::uint64_t>
last_timestamp(std::span<const std::byte> datagram) {
  std::optional<std::uint64_t> stamp;
  md::mold::PacketView(datagram).for_each(
      [&](std::uint64_t, std::span<const std::byte> m) {
        if (m.size() >= 11) {
          stamp = core::load_be48(m.data() + 5);
        }
      });
  return stamp;
}

// Grows only while there is room it reserved and touched up front, like
// LatencyRecorder, so the consumer never allocates or faults mid-run.
template <class T> class Column {
public:
  explicit Column(std::size_t capacity)
      : values_(std::max<std::size_t>(capacity, 1)) {}
  void add(T v) noexcept {
    if (size_ < values_.size()) {
      values_[size_++] = v;
    }
  }
  [[nodiscard]] T operator[](std::size_t i) const noexcept {
    return values_[i];
  }

private:
  std::vector<T> values_;
  std::size_t size_ = 0;
};

} // namespace

int main(int argc, char **argv) {
  try {
    const tools::Args args(argc, argv);
    const auto group_a =
        net::parse_group(args.text("group-a", "239.255.7.10:47010"));
    const std::string b_text = args.text("group-b", "");
    const auto symbols =
        split_commas(args.text("symbols", "AAPL,MSFT,NVDA,AMZN"));
    const auto rerequest_port =
        static_cast<std::uint16_t>(args.number("rerequest", 0));
    const int cpu = static_cast<int>(args.number("cpu", -1));
    const int consumer_cpu = static_cast<int>(args.number("consumer-cpu", -1));
    const int fifo = static_cast<int>(args.number("fifo", 0));
    const std::int64_t gap_wait_ns = args.number("gap-wait-us", 100) * 1000;
    const std::int64_t idle_ns =
        args.number("idle-timeout", 5) * 1'000'000'000LL;
    const auto samples =
        static_cast<std::size_t>(args.number("samples", 2'000'000));
    const auto stall_every =
        static_cast<std::uint64_t>(args.number("stall-every", 0));
    const std::int64_t stall_ns = args.number("stall-us", 0) * 1000;
    const std::string dump = args.text("dump", "");

    auto ring = std::make_unique<md::BboRing>();
    md::BboRing *rings[] = {ring.get()};
    std::unique_ptr<net::UdpSocket> recovery;
    md::FeedHandler::Config config;
    config.books = {symbols, 1 << 20};
    config.sequencer.gap_wait_ns = gap_wait_ns;
    if (rerequest_port != 0) {
      recovery = std::make_unique<net::UdpSocket>();
      const net::Endpoint server{0x7f000001, rerequest_port};
      config.request = [&recovery, server](const md::mold::Session &s,
                                           std::uint64_t first,
                                           std::uint16_t n) {
        std::array<std::byte, md::mold::kHeaderSize> req{};
        md::mold::write_header({s, first, n}, req);
        recovery->send_to(server, req);
      };
    }
    md::FeedHandler handler(config, rings);

    net::KernelUdpOptions socket_options;
    socket_options.receive_buffer = static_cast<int>(
        args.number("rcvbuf", 4 << 20)); // bytes: room for bursts
    net::KernelUdpSource feed_a(group_a, socket_options);
    std::unique_ptr<net::KernelUdpSource> feed_b;
    if (!b_text.empty()) {
      feed_b = std::make_unique<net::KernelUdpSource>(net::parse_group(b_text),
                                                      socket_options);
    }

    // The feed thread's hops, per datagram that delivered messages. Every
    // recorder is reserved and touched before "listening" is printed, so the
    // line means ready.
    LatencyRecorder publisher_to_kernel(samples), kernel_to_feed(samples),
        handler_cost(samples);

    // The consumer: pops records until told to stop and the ring is empty.
    std::atomic<bool> feed_done{false};
    LatencyRecorder publisher_to_consumer(samples), feed_to_consumer(samples);
    Column<std::uint64_t> sequence_of(samples);
    Column<std::int64_t> popped_at(samples);
    std::uint64_t records = 0, stale_records = 0, resync_records = 0;
    std::optional<ThreadInterruptions> consumer_interrupted;
    ThreadPlacement consumer_place;
    if (consumer_cpu >= 0) {
      consumer_place.cpu = consumer_cpu;
    }

    if (fifo > 0) {
      consumer_place.fifo_priority = fifo;
    }

    auto consumer = start_placed_thread(consumer_place, [&](std::stop_token) {
      const auto before = thread_interruptions();
      for (;;) {
        const md::BboRecord *r = ring->front();
        if (r == nullptr) {
          if (feed_done.load(std::memory_order_acquire) &&
              ring->front() == nullptr) {
            break;
          }
          continue;
        }

        if ((r->flags & md::BboRecord::kResync) ==
            0) { // a resync's stamps are its last message's, not its own
          const std::int64_t now = steady_ns();
          publisher_to_consumer.record(
              md::itch::elapsed_since(r->timestamp, realtime_ns()));
          feed_to_consumer.record(now - r->received_ns);
          sequence_of.add(r->sequence);
          popped_at.add(now);
        }
        ++records;
        if (r->flags & md::BboRecord::kStale) {
          ++stale_records;
        }

        if (r->flags & md::BboRecord::kResync) {
          ++resync_records;
        }

        ring->pop();
      }

      if (const auto after = thread_interruptions(); before && after) {
        consumer_interrupted = after->since(*before);
      }
    });

    const auto outcome = [](const OsResult &r) {
      return r.ok() ? std::string(" (ok)") : " (failed: " + r.detail + ")";
    };
    std::string placement = "not pinned";
    if (cpu >= 0) {
      placement =
          "cpu " + std::to_string(cpu) + outcome(pin_current_thread(cpu));
    }

    if (fifo > 0) {
      placement += ", SCHED_FIFO " + std::to_string(fifo) +
                   outcome(make_current_thread_realtime(fifo));
    }

    std::string consumer_placement = "not pinned";
    if (consumer_cpu >= 0) {
      consumer_placement =
          "cpu " + std::to_string(consumer_cpu) + outcome(consumer.pinned);
    }

    if (fifo > 0) {
      consumer_placement +=
          ", SCHED_FIFO " + std::to_string(fifo) + outcome(consumer.realtime);
    }

    std::printf("md_feed: listening on %s:%u%s for %zu symbols; feed thread "
                "%s; consumer %s\n",
                net::ipv4_to_string(group_a.group).c_str(), group_a.port,
                feed_b ? (" and " + b_text).c_str() : "", symbols.size(),
                placement.c_str(), consumer_placement.c_str());
    std::fflush(stdout);

    std::uint64_t delivering = 0, stalled_at = 0;
    std::array<net::Datagram, 64> batch;
    std::array<std::byte, md::mold::kMaxDatagram> answer{};
    const auto feed_before = thread_interruptions();
    const std::int64_t clock_offset = realtime_ns() - steady_ns();
    const std::int64_t started = steady_ns();
    std::int64_t last_rx = started;
    bool ended = false;
    for (;;) {
      std::size_t got = 0;
      const auto take = [&](net::PacketSource &src, md::Feed feed) {
        const std::size_t n = src.poll(batch);
        if (n == 0) {
          return;
        }

        const std::int64_t polled =
            realtime_ns(); // when this thread got the batch
        for (std::size_t i = 0; i < n; ++i) {
          const net::Datagram &d = batch[i];
          const std::uint64_t before = handler.sequencer().delivered;
          const std::int64_t t0 = steady_ns();
          handler.on_datagram(t0, feed, d.payload);
          const std::int64_t t1 = steady_ns();
          if (handler.sequencer().delivered == before) {
            // a copy, a heartbeat, or held behind a gap
            continue;
          }

          ++delivering;
          handler_cost.record(t1 - t0);
          if (d.stamp_kind == net::StampKind::kernel_realtime) {
            kernel_to_feed.record(polled - d.stamp_ns);
            if (const auto sent = last_timestamp(d.payload)) {
              publisher_to_kernel.record(
                  md::itch::elapsed_since(*sent, d.stamp_ns));
            }
          }
        }
        got += n;
      };
      take(feed_a, md::Feed::a);
      if (feed_b)
        take(*feed_b, md::Feed::b);
      if (recovery) {
        while (const auto r = recovery->receive(answer)) {
          handler.on_datagram(
              steady_ns(), md::Feed::retransmission,
              std::span<const std::byte>(answer.data(), r->size));
          ++got;
        }
      }
      if (stall_every > 0 && delivering >= stalled_at + stall_every) {
        stalled_at = delivering;
        const std::int64_t until = steady_ns() + stall_ns;
        while (steady_ns() < until) {
        }
      }
      const std::int64_t now = steady_ns();
      handler.tick(now);
      if (got > 0) {
        last_rx = now;
      }

      ended = handler.sequencer().end_of_session > 0;
      if (ended && !handler.gap_open() && handler.dirty() == 0) {
        // the whole session, applied or lost
        break;
      }

      if (now - last_rx > idle_ns) {
        break;
      }
    }
    // On Linux the steady clock is slewed with the realtime clock, so the two
    // drift apart only when the realtime clock is stepped. Allow 500 ppm, the
    // most a clock is slewed, for systems whose steady clock is not.
    const std::int64_t run_ns = steady_ns() - started;
    const std::int64_t moved = realtime_ns() - steady_ns() - clock_offset;
    const bool stepped = std::llabs(moved) > 10'000 + run_ns / 2'000;
    const auto feed_after = thread_interruptions();
    feed_done.store(true, std::memory_order_release);
    consumer.thread.join();

    const auto &sq = handler.sequencer();
    const auto &bk = handler.books().stats();
    std::printf("md_feed: %s; %llu messages delivered (A %llu, B %llu, "
                "re-requested %llu), %llu duplicates, %llu "
                "requests, %llu lost, %llu malformed\n",
                ended ? "end of session" : "stopped after idle timeout",
                static_cast<unsigned long long>(sq.delivered),
                static_cast<unsigned long long>(sq.won[0]),
                static_cast<unsigned long long>(sq.won[1]),
                static_cast<unsigned long long>(sq.won[2]),
                static_cast<unsigned long long>(sq.duplicate),
                static_cast<unsigned long long>(sq.requests),
                static_cast<unsigned long long>(sq.lost),
                static_cast<unsigned long long>(sq.malformed));
    const std::uint64_t book_errors = bk.unknown_order + bk.over_execution +
                                      bk.duplicate_order + bk.book_mismatch +
                                      bk.wrong_instrument + bk.malformed;
    std::printf("md_feed: books: %llu best bid/offer changes, %llu errors; "
                "consumer read %llu records (%llu stale, %llu "
                "resync); ring full %llu times\n",
                static_cast<unsigned long long>(bk.bbo_changes),
                static_cast<unsigned long long>(book_errors),
                static_cast<unsigned long long>(records),
                static_cast<unsigned long long>(stale_records),
                static_cast<unsigned long long>(resync_records),
                static_cast<unsigned long long>(handler.stats().ring_full));
    std::printf(
        "latency of the best bid/offer changes, as the consumer saw them:\n");
    row("publisher -> consumer:", publisher_to_consumer.summarize(), "records");
    row("feed -> consumer:", feed_to_consumer.summarize(), "records");
    std::printf("hops of the datagrams that delivered messages:\n");
    row("publisher -> kernel:", publisher_to_kernel.summarize(), "datagrams");
    row("kernel -> feed thread:", kernel_to_feed.summarize(), "datagrams");
    row("handler:", handler_cost.summarize(), "datagrams");

    // The slowest records end to end. A stall shows up as a run of
    // neighbours, each a little less late than the one before it.
    const auto e2e = publisher_to_consumer.samples();
    std::vector<std::size_t> order(e2e.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    const std::size_t shown = std::min<std::size_t>(5, order.size());
    std::partial_sort(
        order.begin(), order.begin() + static_cast<std::ptrdiff_t>(shown),
        order.end(),
        [&](std::size_t a, std::size_t b) { return e2e[a] > e2e[b]; });
    if (shown > 0) {
      std::printf("slowest records, end to end:");
    }

    for (std::size_t k = 0; k < shown; ++k) {
      const std::size_t i = order[k];
      std::printf("%s seq %llu at %.3f s %.2f us", k == 0 ? "" : ";",
                  static_cast<unsigned long long>(sequence_of[i]),
                  static_cast<double>(popped_at[i] - started) / 1e9,
                  static_cast<double>(e2e[i]) / 1000.0);
    }

    if (shown > 0) {
      std::printf("\n");
    }

    std::printf(
        "realtime clock: moved %+.1f us against the steady clock in %.1f s%s\n",
        static_cast<double>(moved) / 1000.0, static_cast<double>(run_ns) / 1e9,
        stepped ? ": STEPPED, so the publisher -> hops above are wrong" : "");

    if (feed_before && feed_after && consumer_interrupted) {
      const auto feed = feed_after->since(*feed_before);
      std::printf("interruptions during the run: feed thread preempted %ld "
                  "times, %ld page faults; consumer "
                  "preempted %ld times, %ld page faults\n",
                  feed.involuntary_switches,
                  feed.minor_faults + feed.major_faults,
                  consumer_interrupted->involuntary_switches,
                  consumer_interrupted->minor_faults +
                      consumer_interrupted->major_faults);
    }

    if (!dump.empty()) {
      std::FILE *out = std::fopen(dump.c_str(), "w");
      if (out == nullptr) {
        throw std::runtime_error("cannot write " + dump);
      }

      std::fprintf(out, "record,sequence,at_ns,publisher_to_consumer_ns,feed_"
                        "to_consumer_ns\n");
      const auto local = feed_to_consumer.samples();
      for (std::size_t i = 0; i < e2e.size(); ++i) {
        std::fprintf(out, "%zu,%llu,%lld,%lld,%lld\n", i,
                     static_cast<unsigned long long>(sequence_of[i]),
                     static_cast<long long>(popped_at[i] - started),
                     static_cast<long long>(e2e[i]),
                     static_cast<long long>(local[i]));
      }
      std::fclose(out);
    }
    for (const auto &s : symbols) {
      const auto *book = handler.books().book(handler.books().locate_of(s));
      std::printf("book %s %016llx\n", s.c_str(),
                  static_cast<unsigned long long>(book ? book->digest() : 0));
    }
    std::fflush(stdout);
    return sq.lost > 0 || handler.stale() ? 1 : 0;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "md_feed: %s\n", e.what());
    return 2;
  }
}
