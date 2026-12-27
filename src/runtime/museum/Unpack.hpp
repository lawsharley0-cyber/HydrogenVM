// The two packings that game data comes in beside zlib's. For the game museum (Museum.hpp).
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Hydrogen::Museum {

// `properties`: the five bytes that a stream begins with; `in`: what follows them. False: damaged.
bool unpackLzma(std::span<const uint8_t> properties, std::span<const uint8_t> in, size_t size, std::vector<uint8_t>& out);
bool unpackLz4(std::span<const uint8_t> in, size_t size, std::vector<uint8_t>& out);

} // namespace Hydrogen::Museum
