#pragma once

#include <string>
#include <unordered_set>
#include <memory>

// Foward declarations
class WebsocketSession;
class SessionGuard;

// Represents the shared server state
class SharedState {
public:
  explicit SharedState(std::string doc_root);

  std::string_view doc_root() const noexcept {
    return doc_root_;
  }

  /// @brief Deliver a message to every connected session
  void broadcast(std::string message);

private:
  // Membership is managed exclusively through SessionGuard, so that a session
  // can never leave itself registered after it dies/disconnects
  friend class SessionGuard;

  void join(WebsocketSession& session);
  void leave(WebsocketSession& session) noexcept;

  std::string doc_root_;
  std::unordered_set<WebsocketSession*> sessions_;
};

