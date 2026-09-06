cmake_minimum_required(VERSION 3.20)

project(lab6
  VERSION 1.0.0
  DESCRIPTION "Microsecond benchmark"
  LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF) # -std=c++20, not -std=gnu++20
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(fmt REQUIRED)

add_executable(micro_bench ./src/micro_bench.cpp)

target_link_libraries(micro_bench PRIVATE fmt::fmt)

target_compile_options(micro_bench
  PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Wconversion
    -Wshadow)
