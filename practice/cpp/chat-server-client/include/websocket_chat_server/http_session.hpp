#pragma once

#include "websocket_chat_server/net.hpp"
#include "websocket_chat_server/beast.hpp"
#include "websocket_chat_server/shared_state.hpp"

// STL
#include <memory>

class HTTPSession {
public:
  static boost::asio::awaitable<void> run(
      boost::beast::tcp_stream stream,
      std::shared_ptr<SharedState> state
      );
};
