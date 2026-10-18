add_library(hft_net
  # src/kernel_udp.cpp
  src/packet_source.cpp
  src/timestamping.cpp)
  # src/udp_frame.cpp
  # src/udp_socket.cpp)
add_library(hft::net ALIAS hft_net)
target_include_directories(hft_net PUBLIC include)
target_link_libraries(hft_net PUBLIC hft::common)
hft_target_defaults(hft_net)

# if(HFT_BUILD_TESTS)
#   add_executable(hft_net_tests
#     test/kernel_udp_test.cpp
#     test/packet_source_test.cpp
#     test/timestamping_test.cpp
#     test/udp_frame_test.cpp
#     test/udp_socket_test.cpp)
#   target_link_libraries(hft_net_tests PRIVATE hft::net GTest::gtest_main)
#   hft_target_defaults(hft_net_tests)
#   gtest_discover_tests(hft_net_tests DISCOVERY_MODE PRE_TEST)
# endif()
#
# if(HFT_BUILD_BENCHMARKS)
#   add_executable(hft_net_bench bench/net_bench.cpp)
#   target_link_libraries(hft_net_bench PRIVATE hft::net benchmark::benchmark)
#   hft_target_defaults(hft_net_bench)
# endif()
#
# # The DPDK backend, when libdpdk is installed.
# option(HFT_WITH_DPDK "Build the DPDK PacketSource when pkg-config finds libdpdk" ON)
# if(HFT_WITH_DPDK)
#   find_package(PkgConfig QUIET)
#   if(PkgConfig_FOUND)
#     pkg_check_modules(DPDK QUIET IMPORTED_TARGET libdpdk)
#   endif()
# endif()
#
# if(DPDK_FOUND)
#   message(STATUS "DPDK ${DPDK_VERSION}: building the DPDK PacketSource")
#   add_library(hft_net_dpdk src/dpdk_source.cpp)
#   add_library(hft::net_dpdk ALIAS hft_net_dpdk)
#   target_link_libraries(hft_net_dpdk PUBLIC hft::net PkgConfig::DPDK)
#   hft_target_defaults(hft_net_dpdk)
#
#   if(HFT_BUILD_TESTS)
#     add_executable(hft_net_dpdk_tests test/dpdk_source_test.cpp)
#     target_link_libraries(hft_net_dpdk_tests PRIVATE hft::net_dpdk GTest::gtest)
#     hft_target_defaults(hft_net_dpdk_tests)
#     gtest_discover_tests(hft_net_dpdk_tests DISCOVERY_MODE PRE_TEST)
#   endif()
#   if(HFT_BUILD_BENCHMARKS)
#     target_link_libraries(hft_net_bench PRIVATE hft::net_dpdk)
#     target_compile_definitions(hft_net_bench PRIVATE HFT_HAVE_DPDK=1)
#   endif()
# else()
#   message(STATUS "libdpdk not found: the DPDK PacketSource is not built")
# endif()
#
# # The AF_XDP backend, on Linux with libxdp, libbpf and clang.
# option(HFT_WITH_AFXDP "Build the AF_XDP PacketSource when libxdp, libbpf and clang are found" ON)
# if(HFT_WITH_AFXDP AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
#   find_package(PkgConfig QUIET)
#   if(PkgConfig_FOUND)
#     pkg_check_modules(XDP QUIET IMPORTED_TARGET libxdp libbpf)
#   endif()
#   # The XDP program is C for the BPF target, which only clang compiles.
#   find_program(HFT_BPF_CLANG NAMES clang clang-21 clang-20 clang-19 clang-18)
# endif()
#
# if(XDP_FOUND AND HFT_BPF_CLANG)
#   message(STATUS "libxdp, libbpf and ${HFT_BPF_CLANG}: building the AF_XDP PacketSource")
#   set(bpf_source ${CMAKE_CURRENT_SOURCE_DIR}/bpf/xdp_steer.bpf.c)
#   set(bpf_object ${CMAKE_CURRENT_BINARY_DIR}/xdp_steer.bpf.o)
#   set(bpf_include ${CMAKE_CURRENT_BINARY_DIR}/generated/xdp_steer.bpf.inc)
#   add_custom_command(
#     OUTPUT ${bpf_object}
#     COMMAND ${HFT_BPF_CLANG} -target bpf -O2 -g -Wall -Werror
#             -idirafter /usr/include/${CMAKE_LIBRARY_ARCHITECTURE}
#             -c ${bpf_source} -o ${bpf_object}
#     DEPENDS ${bpf_source}
#     COMMENT "Compiling the XDP program for the BPF target")
#   add_custom_command(
#     OUTPUT ${bpf_include}
#     COMMAND ${CMAKE_COMMAND} -DINPUT=${bpf_object} -DOUTPUT=${bpf_include}
#             -P ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake
#     DEPENDS ${bpf_object} ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake
#     COMMENT "Embedding the XDP program")
#
#   add_library(hft_net_afxdp src/afxdp_source.cpp ${bpf_include})
#   add_library(hft::net_afxdp ALIAS hft_net_afxdp)
#   target_include_directories(hft_net_afxdp PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
#   target_link_libraries(hft_net_afxdp PUBLIC hft::net PRIVATE PkgConfig::XDP)
#   hft_target_defaults(hft_net_afxdp)
#
#   if(HFT_BUILD_TESTS)
#     # Needs root for everything but option checks; without it those tests skip.
#     add_executable(hft_net_afxdp_tests test/afxdp_source_test.cpp)
#     target_link_libraries(hft_net_afxdp_tests PRIVATE hft::net_afxdp PkgConfig::XDP GTest::gtest)
#     hft_target_defaults(hft_net_afxdp_tests)
#     gtest_discover_tests(hft_net_afxdp_tests DISCOVERY_MODE PRE_TEST)
#   endif()
# else()
#   message(STATUS "AF_XDP PacketSource not built (needs Linux, libxdp, libbpf and clang)")
# endif()
