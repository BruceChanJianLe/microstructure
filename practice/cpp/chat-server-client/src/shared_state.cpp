#include "websocket_chat_server/shared_state.hpp"
#include "websocket_chat_server/websocket_session.hpp"

SharedState::SharedState(std::string doc_root)
  : doc_root_(std::move(doc_root)) {
}

void SharedState::broadcast(std::string message) {
  // The message is shared by every session rather than copied once per
  // recipient, each session holds it alive until its own write completes
  auto const ss = std::make_shared<const std::string>(std::move(message));
}

void SharedState::join(WebsocketSession& session) {
  sessions_.insert(&session);
}

void SharedState::leave(WebsocketSession& session) noexcept {
  sessions_.erase(&session);
}
