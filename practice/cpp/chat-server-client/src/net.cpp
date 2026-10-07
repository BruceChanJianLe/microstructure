#include "websocket_chat_server/net.hpp"
#include "websocket_chat_server/beast.hpp"

// STL
#include <print>
#include <string_view>

void reportException(std::exception_ptr ep) {
  if (!ep) {
    return;
  }

  try {
    std::rethrow_exception(ep);
  } catch (const std::exception &e) {
    // Boost.System appends the throwing source location to what(), e.g.
    // "bind: Address already in use [system:98 at /usr/...]". The location
    // is noise in a server log, so we keep only what precedes it.
    std::string_view message{e.what()};
    if (const auto pos = message.find(" ["); pos != std::string_view::npos) {
      message = message.substr(0, pos);
    }

    std::println(stderr, "error: {}", message);
  }
}

bool isExpectedDisconnect(const boost::system::error_code &ec) {
  using namespace boost::asio::error;
  using namespace boost::beast;
  return ec == operation_aborted
    || ec == connection_reset
    || ec == broken_pipe
    || ec == error::timeout
    || ec == websocket::error::closed;
}
