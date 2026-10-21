# net: how market data reaches us.
add_library(hft_net
  src/kernel_udp.cpp
  src/packet_source.cpp
  src/udp_frame.cpp)
add_library(hft::net ALIAS hft_net)
target_include_directories(hft_net PUBLIC include)
target_link_libraries(hft_net PUBLIC hft::common)
hft_target_defaults(hft_net)

if(HFT_BUILD_TESTS)
  add_executable(hft_net_tests
    test/kernel_udp_test.cpp
    test/packet_source_test.cpp
    test/udp_frame_test.cpp)
  target_link_libraries(hft_net_tests PRIVATE hft::net GTest::gtest_main)
  hft_target_defaults(hft_net_tests)
  gtest_discover_tests(hft_net_tests DISCOVERY_MODE PRE_TEST)
endif()
