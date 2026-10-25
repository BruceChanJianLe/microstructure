// rx_bench: measure the receive path, in microseconds.

// Receives mcast_send's numbered, timestamped datagrams through a
// PacketSource and reports latency percentiles, loss and reordering:

// rx_bench --backend kernel --group 239.255.0.1:5001 --count 100000 --cpu 2
// --fifo 10

// rx_bench --backend dpdk --eal "-l 2 -a 0000:81:00.0" --group 239.255.0.1:5001

// With sender and receiver on one host, both use the same clocks, so the
// one-way latency needs no clock synchronisation.

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "args.hpp"
#include "hft/common/clock.hpp"
#include "hft/common/cpu.hpp"
#include "hft/common/latency.hpp"
#include "hft/net/bench_message.hpp"
#include "hft/net/kernel_udp.hpp"
#if defined(HFT_HAVE_DPDK)
#include "hft/net/dpdk_source.hpp"
#endif

namespace {

#if defined(HFT_HAVE_DPDK)
std::vector<std::string> split(const std::string &text) {
  std::istringstream in(text);
  std::vector<std::string> words;
  for (std::string w; in >> w;)
    words.push_back(w);
  return words;
}
#endif

void row(const char *label, const hft::LatencySummary &s) {
  if (s.count == 0) {
    std::printf("  %-26s (no samples)\n", label);
    return;
  }
  const auto us = [](std::int64_t ns) {
    return static_cast<double>(ns) / 1000.0;
  };
  std::printf("  %-26s min %7.2f  p50 %7.2f  p90 %7.2f  p99 %7.2f  p99.9 %8.2f "
              " max %9.2f us\n",
              label, us(s.min), us(s.p50), us(s.p90), us(s.p99), us(s.p999),
              us(s.max));
}

} // namespace

int main(int argc, char **argv) {
  try {
    const hft::tools::Args args(argc, argv);
    const std::string backend = args.text("backend", "kernel");
    const auto group =
        hft::net::parse_group(args.text("group", "239.255.0.1:5001"));
    const auto count = static_cast<std::size_t>(args.number("count", 100'000));
    const auto warmup =
        static_cast<std::uint64_t>(args.number("warmup", 1'000));
    const int cpu = static_cast<int>(args.number("cpu", -1));
    const int fifo = static_cast<int>(args.number("fifo", 0));
    const std::int64_t timeout_ns =
        args.number("timeout", 60) * 1'000'000'000LL;

    // Place this thread before the hot loop starts.
    std::string placement = "not pinned, normal scheduling";
    if (cpu >= 0) {
      const auto r = hft::pin_current_thread(cpu);
      placement = "cpu " + std::to_string(cpu) +
                  (r.ok() ? " (ok)" : " (failed: " + r.detail + ")");
    }
    if (fifo > 0) {
      const auto r = hft::make_current_thread_realtime(fifo);
      placement += ", SCHED_FIFO " + std::to_string(fifo) +
                   (r.ok() ? " (ok)" : " (failed: " + r.detail + ")");
    }

#if defined(HFT_HAVE_DPDK)
    std::optional<hft::net::Eal> eal;
#endif
    std::unique_ptr<hft::net::PacketSource> source;
    if (backend == "kernel") {
      source = std::make_unique<hft::net::KernelUdpSource>(group);
    } else if (backend == "dpdk") {
#if defined(HFT_HAVE_DPDK)
      eal.emplace(split(args.text("eal", "-l 0 --in-memory")));
      hft::net::DpdkOptions options;
      options.port = static_cast<std::uint16_t>(args.number("port", 0));
      options.group = group;
      source = std::make_unique<hft::net::DpdkSource>(options);
#else
      std::fprintf(stderr,
                   "rx_bench: built without DPDK (libdpdk was not found)\n");
      return 2;
#endif
    } else {
      std::fprintf(stderr, "rx_bench: --backend must be kernel or dpdk\n");
      return 2;
    }

    hft::LatencyRecorder one_way(
        count); // sender steady clock -> our steady clock
    hft::LatencyRecorder to_kernel(count); // sender realtime -> kernel RX stamp
    hft::LatencyRecorder kernel_to_us(count); // kernel RX stamp -> our realtime
    std::uint64_t seen = 0, lost = 0, reordered = 0, foreign = 0, next_seq = 0;
    std::array<hft::net::Datagram, 32> batch;

    std::printf("rx_bench: %s backend, group %s:%u, waiting for %zu messages "
                "(+%llu warm-up)\n",
                std::string(source->name()).c_str(),
                hft::net::ipv4_to_string(group.group).c_str(), group.port,
                count, static_cast<unsigned long long>(warmup));
    std::printf("  placement: %s\n", placement.c_str());
    std::fflush(stdout);

    const std::int64_t start = hft::steady_ns();
    while (one_way.count() < count && hft::steady_ns() - start < timeout_ns) {
      const std::size_t n = source->poll(batch); // busy poll: never sleeps
      if (n == 0)
        continue;
      const std::int64_t now_steady = hft::steady_ns();
      const std::int64_t now_real = hft::realtime_ns();
      for (std::size_t i = 0; i < n; ++i) {
        const auto message = hft::net::decode(batch[i].payload);
        if (!message) {
          ++foreign;
          continue;
        }
        if (message->seq < next_seq) {
          ++reordered;
        } else {
          lost += message->seq - next_seq;
          next_seq = message->seq + 1;
        }
        if (seen++ < warmup)
          continue;
        one_way.record(now_steady - message->sent_steady_ns);
        if (batch[i].stamp_kind == hft::net::StampKind::kernel_realtime) {
          to_kernel.record(batch[i].stamp_ns - message->sent_realtime_ns);
          kernel_to_us.record(now_real - batch[i].stamp_ns);
        }
      }
    }

    const auto stats = source->stats();
    std::printf("received %zu measured messages\n", one_way.count());
    if (one_way.count() > 0) {
      // Where in the run the slowest message was: a one-off at the start
      // points at warm-up effects, a spike mid-run at the environment.
      const auto samples = one_way.samples();
      const auto worst = std::max_element(samples.begin(), samples.end());
      std::printf("  slowest one-way message: #%td of %zu (%.2f us)\n",
                  worst - samples.begin(), samples.size(),
                  static_cast<double>(*worst) / 1000.0);
    }
    row("sender -> us (one way):", one_way.summarize());
    row("sender -> kernel RX stamp:", to_kernel.summarize());
    row("kernel RX stamp -> us:", kernel_to_us.summarize());
    std::printf("  lost %llu, reordered %llu, foreign %llu, truncated %llu, "
                "filtered %llu\n",
                static_cast<unsigned long long>(lost),
                static_cast<unsigned long long>(reordered),
                static_cast<unsigned long long>(foreign),
                static_cast<unsigned long long>(stats.truncated),
                static_cast<unsigned long long>(stats.filtered));
    return one_way.count() == count ? 0 : 1;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "rx_bench: %s\n", e.what());
    return 2;
  }
}
