#include "websocket_chat_server/listener.hpp"

/// This constructor opens the acceptor, sets reuse_address, binds and
/// listens, reporting any failure by throwing.
Listener::Listener(
    boost::asio::any_io_executor executor,
    boost::asio::ip::tcp::endpoint endpoint
  ) : acceptor_(std::move(executor), std::move(endpoint)) {
  ;
}

auto Listener::run(std::shared_ptr<SharedState> state) -> boost::asio::awaitable<void> {
  for (;;) {
    // Each session gets its own coroutine, so one misbehaving connection
    // cannot stop us accepting the next one
    boost::asio::co_spawn(
        acceptor_.get_executor(),
        HTTPSession::run(
          boost::beast::tcp_stream{co_await acceptor_.async_accept()},
          state),
        reportException
        );
  }
}
