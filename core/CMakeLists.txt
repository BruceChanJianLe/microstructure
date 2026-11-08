# core: data structures and memory for the hot path.
find_package(Threads REQUIRED)
add_library(hft_core INTERFACE)
add_library(hft::core ALIAS hft_core)
target_include_directories(hft_core INTERFACE include)
target_link_libraries(hft_core INTERFACE hft::common)

if(HFT_BUILD_TESTS)
  add_executable(hft_core_tests
    # test/byte_reader_test.cpp
    test/memory_test.cpp
    # test/price_levels_test.cpp
    test/spsc_ring_stress_test.cpp
    test/spsc_ring_test.cpp)
  target_link_libraries(hft_core_tests PRIVATE hft::core GTest::gtest_main)
  hft_target_defaults(hft_core_tests)
  gtest_discover_tests(hft_core_tests DISCOVERY_MODE PRE_TEST)

  # Replaces the global operator new to count allocations: its own program.
  # add_executable(hft_core_alloc_tests test/no_allocation_test.cpp)
  # target_link_libraries(hft_core_alloc_tests PRIVATE hft::core GTest::gtest_main)
  # hft_target_defaults(hft_core_alloc_tests)
  # gtest_discover_tests(hft_core_alloc_tests DISCOVERY_MODE PRE_TEST)

  # A deliberate data race for ThreadSanitizer to report: not a test.
  # add_executable(hft_core_race_demo test/race_demo.cpp)
  # target_link_libraries(hft_core_race_demo PRIVATE Threads::Threads)
  # hft_target_defaults(hft_core_race_demo)
endif()

if(HFT_BUILD_BENCHMARKS)
  # add_executable(hft_core_bench bench/book_bench.cpp bench/memory_bench.cpp bench/ring_bench.cpp)
  add_executable(hft_core_bench bench/memory_bench.cpp bench/ring_bench.cpp)
  target_link_libraries(hft_core_bench PRIVATE hft::core benchmark::benchmark_main)
  hft_target_defaults(hft_core_bench)
endif()
