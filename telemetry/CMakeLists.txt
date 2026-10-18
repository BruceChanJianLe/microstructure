# telemetry: timestamps, histograms and metrics out of the hot path.
add_library(hft_telemetry
  src/clock_status.cpp)
  # src/exposition.cpp
  # src/hdr_histogram.cpp
  # src/metrics_file.cpp)
add_library(hft::telemetry ALIAS hft_telemetry)
target_include_directories(hft_telemetry PUBLIC include)
target_link_libraries(hft_telemetry PUBLIC hft::common hft::core)
hft_target_defaults(hft_telemetry)

# if(HFT_BUILD_TESTS)
#   add_executable(hft_telemetry_tests
#     test/clock_status_test.cpp
#     test/event_ring_test.cpp
#     test/exposition_test.cpp
#     test/hdr_histogram_test.cpp
#     test/metrics_file_test.cpp)
#   target_link_libraries(hft_telemetry_tests PRIVATE hft::telemetry GTest::gtest_main)
#   hft_target_defaults(hft_telemetry_tests)
#   gtest_discover_tests(hft_telemetry_tests DISCOVERY_MODE PRE_TEST)
#
#   # Replaces the global operator new to count allocations: its own program.
#   add_executable(hft_telemetry_alloc_tests test/no_allocation_test.cpp)
#   target_link_libraries(hft_telemetry_alloc_tests PRIVATE hft::telemetry GTest::gtest_main)
#   hft_target_defaults(hft_telemetry_alloc_tests)
#   gtest_discover_tests(hft_telemetry_alloc_tests DISCOVERY_MODE PRE_TEST)
# endif()
#
# # The Prometheus configuration, and the alert rules against their tests,
# # where promtool is installed (it comes with Prometheus's release tarball).
# find_program(HFT_PROMTOOL promtool)
# if(HFT_BUILD_TESTS AND HFT_PROMTOOL)
#   add_test(NAME Monitoring.PrometheusConfig COMMAND ${HFT_PROMTOOL} check config prometheus.yml
#            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/monitoring)
#   add_test(NAME Monitoring.AlertRules COMMAND ${HFT_PROMTOOL} test rules rules_test.yml
#            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/monitoring)
# endif()
#
# if(HFT_BUILD_BENCHMARKS)
#   add_executable(hft_telemetry_bench bench/telemetry_bench.cpp)
#   target_link_libraries(hft_telemetry_bench PRIVATE hft::telemetry benchmark::benchmark)
#   hft_target_defaults(hft_telemetry_bench)
# endif()
