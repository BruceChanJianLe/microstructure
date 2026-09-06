#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <utility>

template <class F, class ... Args>
  auto test(F f, Args &&... args) {
    using namespace std;
    using namespace std::chrono;

    auto pre = high_resolution_clock::now();
    auto res = f(std::forward<Args>(args)...);
    auto post = high_resolution_clock::now();

    return pair{ res, post - pre };
  }

std::uint64_t test_workload() {
  volatile std::uint64_t value = 0;

  for (std::uint64_t i = 0; i < 1'000'000; ++i) {
    value += i;
  }

  return value;
}

#include <fmt/core.h>

int main ([[maybe_unused]] int argc, [[maybe_unused]] char *argv[])
{
  using namespace std;
  using namespace std::chrono;

  auto [res, dt] = test(test_workload);
  fmt::print("Workload elapsed: {} us\n",
      duration_cast<microseconds>(dt).count());
  return static_cast<int>(res);
}
