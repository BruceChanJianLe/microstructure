#pragma once

#include <boost/asio.hpp>

// coroutine support
#include <boost/asio/experimental/awaitable_operators.hpp>
#include <boost/asio/experimental/channel.hpp>

// STL
#include <exception>

/**
 * @brief Report an exception that escaped a spawned coroutine.
 *
 * Suitable as the completion token for boost::asio::co_spawn. Errors that
 * only mean the peer went away are filtered out by the sessions themselves,
 * so anything that reaches here is worth printing.
 */
void reportException(std::exception_ptr ep);

/**
 * @brief Report whether an error just means the connection ended.
 *
 * Peers disconnect, time out and vanish constantly; none of that is a server
 * fault, and logging it would drown out the errors that are.
 */
bool isExpectedDisconnect(boost::system::error_code const& ec);
