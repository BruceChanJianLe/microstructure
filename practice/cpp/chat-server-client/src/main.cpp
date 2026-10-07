#include <websocket_chat_server/shared_state.hpp>
#include <boost/asio.hpp>

#include <print>

int main (int argc, char *argv[]) {
  if (argc != 4) {
    std::println(stderr,
      "Usage: websocket_chat_server <address> <port> <doc_root>\n"
      "Example:\n"
      "         websocket_chat_server 0.0.0.0 8080 .");
    return EXIT_FAILURE;
  }

  boost::system::error_code ec;
  const auto address = boost::asio::ip::make_address(argv[1], ec);
  if (ec) {
    std::println(stderr, "bad address '{}': {}", argv[1], ec.message());
    return EXIT_FAILURE;
  }

  const auto port_arg = std::string_view{argv[2]};
  unsigned short port{};
  const auto [end, port_ec] = std::from_chars(
      port_arg.data(), port_arg.data() + port_arg.size(), port);

  if (port_ec != std::errc{} || end != port_arg.data() + port_arg.size()) {
    std::println(stderr, "bad port '{}': ",port_arg);
    return EXIT_FAILURE;
  }

  auto doc_root = argv[3];

  // Info io this is a single threaded program
  boost::asio::io_context ioc{1};

  ;

  return EXIT_SUCCESS;
}
