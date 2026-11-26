#include "hft/net/packet_source.hpp"

#include <charconv>
#include <stdexcept>
#include <string>

namespace hft::net {

std::uint32_t parse_ipv4(std::string_view text) {
  std::uint32_t addr = 0;
  const char *p = text.data();
  const char *end = text.data() + text.size();
  for (int octet = 0; octet < 4; ++octet) {
    unsigned value = 0;
    const auto [next, ec] = std::from_chars(p, end, value);
    if (ec != std::errc{} || next == p || value > 255) {
      throw std::invalid_argument("bad IPv4 address '" + std::string(text) +
                                  "'");
    }
    addr = (addr << 8) | value;
    p = next;
    if (octet < 3) {
      if (p == end || *p != '.') {
        throw std::invalid_argument("bad IPv4 address '" + std::string(text) +
                                    "'");
      }
      ++p;
    }
  }
  if (p != end)
    throw std::invalid_argument("bad IPv4 address '" + std::string(text) + "'");
  return addr;
}

std::string ipv4_to_string(std::uint32_t addr) {
  return std::to_string(addr >> 24) + '.' +
         std::to_string((addr >> 16) & 0xff) + '.' +
         std::to_string((addr >> 8) & 0xff) + '.' + std::to_string(addr & 0xff);
}

MulticastGroup parse_group(std::string_view text) {
  MulticastGroup out;
  const std::size_t at = text.find('@');
  if (at != std::string_view::npos) {
    out.interface = parse_ipv4(text.substr(at + 1));
    text = text.substr(0, at);
  }
  const std::size_t colon = text.rfind(':');
  if (colon == std::string_view::npos) {
    throw std::invalid_argument("expected group:port, got '" +
                                std::string(text) + "'");
  }
  out.group = parse_ipv4(text.substr(0, colon));
  if ((out.group >> 28) != 0xe) {
    throw std::invalid_argument(ipv4_to_string(out.group) +
                                " is not a multicast address (224.0.0.0/4)");
  }
  const std::string_view port = text.substr(colon + 1);
  unsigned value = 0;
  const auto [next, ec] =
      std::from_chars(port.data(), port.data() + port.size(), value);
  if (ec != std::errc{} || next != port.data() + port.size() || value == 0 ||
      value > 65535) {
    throw std::invalid_argument("bad UDP port '" + std::string(port) + "'");
  }
  out.port = static_cast<std::uint16_t>(value);
  return out;
}
} // namespace hft::net
