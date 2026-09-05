cmake_minimum_required(VERSION 3.20)

project(lab4
  VERSION 1.0.0
  DESCRIPTION "SCHED_FIFO thread with std::jthread lifetime management"
  LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF) # -std=c++20, not -std=gnu++20
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Threads::Threads is the portable way to get -pthread. It sets both the
# compile flag and the link flag, which plain "-lpthread" does not.
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

find_package(fmt REQUIRED)

add_executable(fifo_demo ./src/fifo_demo.cpp)

target_link_libraries(fifo_demo
  PRIVATE
    Threads::Threads
    fmt::fmt)

target_compile_options(fifo_demo
  PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Wconversion
    -Wshadow)
