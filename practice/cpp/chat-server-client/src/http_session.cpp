#include "websocket_chat_server/http_session.hpp"
#include "websocket_chat_server/websocket_session.hpp"

// STL
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <ranges>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

/// Handy functions

namespace {
  // How long a connection may stay idle waiting for a request
  constexpr auto request_timeout = std::chrono::seconds(30);

  // Return reasonble mime type based on extension of a file.
  std::string_view mime_type(const std::filesystem::path &path) {
    static constexpr std::pair<std::string_view, std::string_view> types[] {
      {".htm",   "text/html"},
      {".html",  "text/html"},
      {".css",   "text/css"},
      {".txt",   "text/plain"},
      {".js",    "text/javascript"},
      {".json",  "application/json"},
      {".xml",   "application/xml"},
      {".wasm",  "application/wasm"},
      {".flv",   "video/x-flv"},
      {".mp4",   "video/mp4"},
      {".webm",  "video/webm"},
      {".png",   "image/png"},
      {".jpe",   "image/jpeg"},
      {".jpeg",  "image/jpeg"},
      {".jpg",   "image/jpeg"},
      {".gif",   "image/gif"},
      {".bmp",   "image/bmp"},
      {".ico",   "image/vnd.microsoft.icon"},
      {".tiff",  "image/tiff"},
      {".tif",   "image/tiff"},
      {".svg",   "image/svg+xml"},
      {".svgz",  "image/svg+xml"},
      {".webp",  "image/webp"},
      {".woff",  "font/woff"},
      {".woff2", "font/woff2"},
    };

    auto const ext = path.extension().string();
    auto const it = std::ranges::find_if(types,
        [&ext](const auto &entry)
        { return boost::beast::iequals(entry.first, ext); });

    static constexpr std::string_view default_mime_type = "application/octet-stream";
    return it != std::ranges::end(types) ? it->second : default_mime_type;
  }
}
