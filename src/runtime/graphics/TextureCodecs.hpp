// CPU decoders for Android compressed GLES textures.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace Hydrogen::Graphics {

struct DecodedTexture {
    // Color formats use four RGBA8 components, in source row order.
    // EAC R11/RG11 use one or two normalized float components, preserving signed values.
    int components = 4;
    bool srgb = false;
    std::vector<uint8_t> rgba;
    std::vector<float> redGreen;
};

// Exact GLES byte count, including the minimum PVRTC1 footprint. Empty means
// an unsupported format or invalid dimensions (PVRTC1 requires powers of two).
std::optional<size_t> compressedTextureSize(uint32_t format, int width, int height);

std::optional<DecodedTexture> decodeCompressedTexture(uint32_t format, int width, int height,
                                                      std::span<const uint8_t> data);

// A picture (straight RGBA8, in source row order) in one of the formats that games ship: PVRTC1 (powers of two only), ETC1
// (0x9274, no alpha), ETC2 with alpha (0x9278) and DXT. Empty: any other. TextureEncoders.cpp.
std::vector<uint8_t> encodeCompressedTexture(uint32_t format, int width, int height, std::span<const uint8_t> rgba);

} // namespace Hydrogen::Graphics
