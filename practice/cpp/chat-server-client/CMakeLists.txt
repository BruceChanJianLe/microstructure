cmake_minimum_required(VERSION 3.25)
project(cpp_chat_server)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(Boost 1.81 REQUIRED)
find_package(Threads REQUIRED)

add_executable(websocket_chat_server
  ./src/main.cpp
  ./src/http_session.cpp
  ./src/listener.cpp
  ./src/net.cpp
  ./src/shared_state.cpp
  ./src/websocket_session.cpp
)

target_include_directories(websocket_chat_server
  PRIVATE
    include
)

target_link_directories(websocket_chat_server
  PRIVATE
    Boost::headers
    Threads::Threads
)
