// Cost of reading each clock.

#include <benchmark/benchmark.h>

#include <cstdint>

#include "hft/common/clock.hpp"

namespace {

void BM_SteadyNs(benchmark::State &state) {
  for (auto _ : state) {
    benchmark::DoNotOptimize(hft::steady_ns());
  }
}
BENCHMARK(BM_SteadyNs);

void BM_Cycles(benchmark::State &state) {
  for (auto _ : state) {
    benchmark::DoNotOptimize(hft::cycles());
  }
}
BENCHMARK(BM_Cycles);

void BM_CyclesToNs(benchmark::State &state) {
  const auto clock = hft::CycleClock::from_hz(3.0e9);
  std::uint64_t ticks = 12'345;
  for (auto _ : state) {
    benchmark::DoNotOptimize(ticks);
    benchmark::DoNotOptimize(clock.to_ns(ticks));
  }
}
BENCHMARK(BM_CyclesToNs);

} // namespace
