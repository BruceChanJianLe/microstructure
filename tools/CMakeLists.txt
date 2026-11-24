# Small command-line tools built on the stack libraries.
add_executable(clock_probe clock_probe.cpp)
target_link_libraries(clock_probe PRIVATE hft::common)
hft_target_defaults(clock_probe)

add_executable(host_check host_check.cpp)
target_link_libraries(host_check PRIVATE hft::common)
hft_target_defaults(host_check)

# Receive-path benchmark: a sender and a receiver.
add_executable(mcast_send mcast_send.cpp)
target_link_libraries(mcast_send PRIVATE hft::net)
hft_target_defaults(mcast_send)

add_executable(rx_bench rx_bench.cpp)
target_link_libraries(rx_bench PRIVATE hft::net)
if(TARGET hft::net_dpdk)
  target_link_libraries(rx_bench PRIVATE hft::net_dpdk)
  target_compile_definitions(rx_bench PRIVATE HFT_HAVE_DPDK=1)
endif()
hft_target_defaults(rx_bench)

# Market data: the ITCH publisher and the feed handler.
add_executable(itch_publish itch_publish.cpp)
target_link_libraries(itch_publish PRIVATE hft::md hft::net)
hft_target_defaults(itch_publish)

add_executable(md_feed md_feed.cpp)
target_link_libraries(md_feed PRIVATE hft::md hft::net)
hft_target_defaults(md_feed)

# The publisher and the feed handler end to end and under faults.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(HFT_BUILD_TESTS AND Python3_Interpreter_FOUND)
  add_test(NAME MdFeed.EndToEnd
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/md_e2e_test.py
                   --publish $<TARGET_FILE:itch_publish> --feed $<TARGET_FILE:md_feed>)
  set_tests_properties(MdFeed.EndToEnd PROPERTIES RUN_SERIAL TRUE TIMEOUT 300)
endif()
