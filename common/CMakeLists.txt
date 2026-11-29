# common: building blocks every other module uses.
find_package(Threads REQUIRED)

add_library(hft_common
  src/clock.cpp
  src/cpu.cpp
  src/hugepages.cpp
  src/latency.cpp)
add_library(hft::common ALIAS hft_common)
target_include_directories(hft_common PUBLIC include)
target_compile_features(hft_common PUBLIC cxx_std_20)
target_link_libraries(hft_common PUBLIC Threads::Threads)
hft_target_defaults(hft_common)

if(HFT_BUILD_TESTS)
  add_executable(hft_common_tests
    test/clock_test.cpp
    test/cpu_test.cpp
    test/hugepages_test.cpp
    test/latency_test.cpp
    test/measure_test.cpp)
  target_link_libraries(hft_common_tests PRIVATE hft::common GTest::gtest_main)
  hft_target_defaults(hft_common_tests)
  gtest_discover_tests(hft_common_tests DISCOVERY_MODE PRE_TEST)
endif()

if(HFT_BUILD_BENCHMARKS)
  add_executable(hft_common_bench bench/clock_bench.cpp)
  target_link_libraries(hft_common_bench PRIVATE hft::common benchmark::benchmark_main)
  hft_target_defaults(hft_common_bench)
endif()
