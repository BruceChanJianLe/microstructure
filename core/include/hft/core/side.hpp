#pragma once

#include <cstdint>

namespace hft::core {

// Which side of the book: buyers' bids or sellers' asks.
enum class Side : std::uint8_t { buy, sell };

} // namespace hft::core
