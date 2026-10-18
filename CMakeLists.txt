cmake_minimum_required(VERSION 3.25)
project(microstructure VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(HFT_BUILD_TESTS "Build the unit tests (GoogleTest)" ON)
option(HFT_BUILD_BENCHMARKS "Build the micro-benchmarks (Google Benchmark)" ON)
option(HFT_WARNINGS_AS_ERRORS "Treat warnings in our own code as errors" ON)
set(HFT_SANITIZE "" CACHE STRING
    "Sanitizers for every target: 'address;undefined' or 'thread' (empty = none)")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(HftCompileOptions)
include(HftDependencies)

if(HFT_BUILD_TESTS)
  enable_testing()
endif()

add_subdirectory(common)
# add_subdirectory(core)
# add_subdirectory(telemetry)
# add_subdirectory(net)
# add_subdirectory(fix)
# add_subdirectory(md)
# add_subdirectory(engine)
# add_subdirectory(risk)
# add_subdirectory(audit)
# add_subdirectory(replica)
add_subdirectory(tools)
