# Small command-line tools built on the stack libraries.
add_executable(clock_probe clock_probe.cpp)
target_link_libraries(clock_probe PRIVATE hft::common)
hft_target_defaults(clock_probe)

add_executable(host_check host_check.cpp)
target_link_libraries(host_check PRIVATE hft::common)
hft_target_defaults(host_check)
