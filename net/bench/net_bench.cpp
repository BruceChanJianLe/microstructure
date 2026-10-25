// Per-packet CPU cost of each receive path.
//   ./build/release/net/hft_net_bench
// Kernel: one send() plus one poll() through the kernel's loopback, per
// datagram. DPDK (when built): rx_burst + parse + filter on a ring port,
// per frame, with the frames already waiting in the ring.

#include <benchmark/benchmark.h>

#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "hft/net/kernel_udp.hpp"
#include "hft/net/udp_frame.hpp"
#if defined(HFT_HAVE_DPDK)
#include "hft/net/dpdk_source.hpp"
#endif

namespace {

constexpr std::uint32_t kGroup = 0xEFFF0909;  // 239.255.9.9
constexpr std::uint16_t kPort = 47909;

std::vector<std::byte> sample_frame() {
  hft::net::FrameSpec spec;
  hft::net::multicast_mac(kGroup, spec.dst_mac);
  spec.src_addr = 0x0A0A0A01;
  spec.dst_addr = kGroup;
  spec.src_port = 40000;
  spec.dst_port = kPort;
  std::vector<std::byte> payload(64, std::byte{0x42});
  std::vector<std::byte> frame(hft::net::udp_frame_size(payload.size()));
  (void)hft::net::build_udp_frame(frame, spec, payload);
  return frame;
}

void BM_ParseUdpFrame(benchmark::State& state) {
  const auto frame = sample_frame();
  for (auto _ : state) {
    auto parsed = hft::net::parse_udp_frame(frame);
    benchmark::DoNotOptimize(parsed);
  }
}
BENCHMARK(BM_ParseUdpFrame);

void BM_KernelSendAndPoll(benchmark::State& state) {
  const hft::net::MulticastGroup group{kGroup, kPort, 0};
  hft::net::KernelUdpSource source(group);
  hft::net::MulticastSender sender(group);
  std::vector<std::byte> payload(64, std::byte{0x42});
  std::array<hft::net::Datagram, 1> batch;
  for (auto _ : state) {
    (void)sender.send(payload);
    while (source.poll(batch) == 0) {
    }
    benchmark::DoNotOptimize(batch[0].payload.data());
  }
}
BENCHMARK(BM_KernelSendAndPoll);

#if defined(HFT_HAVE_DPDK)
// The cost of receiving, not sending: the ring is refilled with timing
// paused, then one burst of 32 frames is polled, parsed and filtered.
hft::net::DpdkSource* g_dpdk = nullptr;  // opened once in main(): ports are per process

void BM_DpdkPollBurst(benchmark::State& state) {
  hft::net::DpdkSource& source = *g_dpdk;
  const auto frame = sample_frame();
  const std::vector<std::span<const std::byte>> frames(32, std::span<const std::byte>(frame));
  std::array<hft::net::Datagram, 32> batch;
  for (auto _ : state) {
    state.PauseTiming();
    (void)source.transmit(frames);
    state.ResumeTiming();
    benchmark::DoNotOptimize(source.poll(batch));
  }
  state.SetItemsProcessed(state.iterations() * 32);
}
BENCHMARK(BM_DpdkPollBurst);
#endif

}  // namespace

int main(int argc, char** argv) {
  benchmark::Initialize(&argc, argv);
#if defined(HFT_HAVE_DPDK)
  std::optional<hft::net::Eal> eal;
  eal.emplace(std::vector<std::string>{"-l", "0", "--in-memory", "--no-pci", "--no-telemetry",
                                       "--iova-mode=va", "--log-level=warning", "--vdev=net_ring0"});
  hft::net::DpdkOptions options;
  options.group = {kGroup, kPort, 0};
  hft::net::DpdkSource dpdk(options);
  g_dpdk = &dpdk;
#endif
  benchmark::RunSpecifiedBenchmarks();
  benchmark::Shutdown();
  return 0;
}
