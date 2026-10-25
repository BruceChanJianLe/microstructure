// mcast_send: send numbered, timestamped datagrams to a multicast group.

// The traffic source for the receive-path benchmark:
//   mcast_send --group 239.255.0.1:5001 --rate 10000 --count 101000 --cpu 4
// --ttl 0 (the default) keeps every packet on this host. Use --ttl 1 and
// --interface <local address> to put them on the wire for another machine.

#include <cstdio>
#include <exception>
#include <vector>

#include "args.hpp"
#include "hft/common/clock.hpp"
#include "hft/common/cpu.hpp"
#include "hft/net/bench_message.hpp"
#include "hft/net/kernel_udp.hpp"

int main(int argc, char **argv) {
  try {
    const hft::tools::Args args(argc, argv);
    const auto group =
        hft::net::parse_group(args.text("group", "239.255.0.1:5001"));
    // datagrams per second; 0 = flat out
    const long long rate = args.number("rate", 10'000);
    const long long count = args.number("count", 101'000);
    const auto size = static_cast<std::size_t>(args.number("size", 64));
    const int cpu = static_cast<int>(args.number("cpu", -1));
    if (size < sizeof(hft::net::BenchMessage)) {
      std::fprintf(stderr, "--size must be at least %zu bytes\n",
                   sizeof(hft::net::BenchMessage));
      return 2;
    }
    if (cpu >= 0) {
      const auto pinned = hft::pin_current_thread(cpu);
      if (!pinned.ok())
        std::fprintf(stderr, "warning: not pinned: %s\n",
                     pinned.detail.c_str());
    }

    hft::net::SenderOptions options;
    options.ttl = static_cast<int>(args.number("ttl", 0));
    const std::string itf = args.text("interface", "");
    if (!itf.empty())
      options.interface = hft::net::parse_ipv4(itf);
    hft::net::MulticastSender sender(group, options);

    std::vector<std::byte> buffer(size);
    const std::int64_t interval = rate > 0 ? 1'000'000'000 / rate : 0;
    const std::int64_t start = hft::steady_ns();
    long long refused = 0;
    for (long long i = 0; i < count; ++i) {
      const std::int64_t due = start + i * interval;
      while (hft::steady_ns() < due) {
      } // spin: sleeping would add scheduler jitter to the send times
      hft::net::BenchMessage message;
      message.seq = static_cast<std::uint64_t>(i);
      message.sent_realtime_ns = hft::realtime_ns();
      message.sent_steady_ns = hft::steady_ns();
      hft::net::encode(message, buffer);
      if (!sender.send(buffer))
        ++refused;
    }
    const double seconds = static_cast<double>(hft::steady_ns() - start) / 1e9;
    std::printf("sent %lld datagrams of %zu bytes to %s:%u in %.2f s (%.0f/s), "
                "refused %lld\n",
                count - refused, size,
                hft::net::ipv4_to_string(group.group).c_str(), group.port,
                seconds, static_cast<double>(count) / seconds, refused);
    return refused == 0 ? 0 : 1;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "mcast_send: %s\n", e.what());
    return 2;
  }
}
