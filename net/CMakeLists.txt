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

# if(HFT_BUILD_BENCHMARKS)
#   add_executable(hft_net_bench bench/net_bench.cpp)
#   target_link_libraries(hft_net_bench PRIVATE hft::net benchmark::benchmark)
#   hft_target_defaults(hft_net_bench)
# endif()

# Find dpdk from root (please refer to readme)
# use HFT_DPDK_INSTALL_DIR to point to other path.
option(HFT_WITH_DPDK "Build the DPDK PacketSource when pkg-config finds libdpdk" ON)
set(HFT_DPDK_INSTALL_DIR "${PROJECT_SOURCE_DIR}/dpdk/install"
  CACHE PATH "Local DPDK install prefix (meson install --destdir/prefix)")
if(HFT_WITH_DPDK)
  if(IS_DIRECTORY "${HFT_DPDK_INSTALL_DIR}/lib/x86_64-linux-gnu")
    set(_dpdk_libdir "${HFT_DPDK_INSTALL_DIR}/lib/x86_64-linux-gnu")
  else()
    set(_dpdk_libdir "${HFT_DPDK_INSTALL_DIR}/lib")
  endif()
  if(IS_DIRECTORY "${_dpdk_libdir}/pkgconfig")
    set(ENV{PKG_CONFIG_PATH} "${_dpdk_libdir}/pkgconfig:$ENV{PKG_CONFIG_PATH}")
  endif()

  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(DPDK QUIET IMPORTED_TARGET libdpdk)
  endif()
endif()

if(DPDK_FOUND)
  message(STATUS "DPDK ${DPDK_VERSION}: building the DPDK PacketSource")
  add_library(hft_net_dpdk src/dpdk_source.cpp)
  add_library(hft::net_dpdk ALIAS hft_net_dpdk)
  target_link_libraries(hft_net_dpdk PUBLIC hft::net PkgConfig::DPDK)
  hft_target_defaults(hft_net_dpdk)

  # if(HFT_BUILD_TESTS)
  #   add_executable(hft_net_dpdk_tests test/dpdk_source_test.cpp)
  #   target_link_libraries(hft_net_dpdk_tests PRIVATE hft::net_dpdk GTest::gtest)
  #   hft_target_defaults(hft_net_dpdk_tests)
  #   gtest_discover_tests(hft_net_dpdk_tests DISCOVERY_MODE PRE_TEST)
  # endif()
  # if(HFT_BUILD_BENCHMARKS)
  #   target_link_libraries(hft_net_bench PRIVATE hft::net_dpdk)
  #   target_compile_definitions(hft_net_bench PRIVATE HFT_HAVE_DPDK=1)
  # endif()
else()
  message(STATUS "libdpdk not found: the DPDK PacketSource is not built")
endif()
