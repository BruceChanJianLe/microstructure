#pragma once

#include <websocket_chat_server/net.hpp>

#include <memory>

// Forward declaration
class SharedState;

/// @brief Accepts incoming connections and launches the sessions
class Listener {
public:
  Listener(
      boost::asio::any_io_executor executor,
      boost::asio::ip::tcp::endpoint endpoint
      );

  /// @brief Start accepting incoming connections
  ///
  /// Runs until cancelled. A connection that fails after being accepted only
  /// takes down tis own sessions.
  boost::asio::awaitable<void> run(std::shared_ptr<SharedState> state);

private:
  boost::asio::ip::tcp::acceptor acceptor_;
};
