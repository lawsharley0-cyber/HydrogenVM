// A game's picture files, for the game museum, the mod workshop and "Remix" (docs/PLAYER_FEATURES.md): read, change, and
// write again as the same kind of file and just as large, so that the game takes the new one for the old one.
#pragma once
#include "runtime/graphics/Graphics.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Hydrogen::Graphics {

// What `decodeImage` reads, and the files that games load straight into textures: PVR (versions 2 and 3, plain colours,
// PVRTC and ETC), PKM, KTX, DDS, TGA, and those packed as .gz or .ccz. Null: another kind, damaged, or more than
// `kLongestArt` a side.
ImagePtr decodeArt(const uint8_t* data, size_t n);
constexpr int kLongestArt = 4096;

// `picture` as the same kind of file as `original`. Empty if that kind can't be written or the picture has another size.
// A JPEG needs the platform's writer.
std::vector<uint8_t> encodeLike(const uint8_t* original, size_t n, const Image& picture);
std::vector<uint8_t> encodePlatformJpeg(const Image& picture);
void setPlatformJpegEncoder(std::function<std::vector<uint8_t>(const Image&)> encoder);

// A texture without a file of its own, as large packs of game data hold them: only its pixels, the first row first.
enum class Pixels : uint8_t {
    None, Rgba8888, Bgra8888, Argb8888, Rgb888, Rgb565, Rgba4444, Argb4444, Rgba5551, Grey, GreyAlpha, Alpha,
    Pvrtc2, Pvrtc2Alpha, Pvrtc4, Pvrtc4Alpha, Etc1, Etc2, Etc2Holes, Etc2Alpha, Dxt1, Dxt3, Dxt5, Atc, AtcAlpha,
};
struct Bare { int width = 0, height = 0; Pixels pixels = Pixels::None; bool smaller = false; };   // `smaller`: smaller versions follow
size_t sizeOf(const Bare& what);   // of the largest version; 0: it can't be
// A PVR, PKM, KTX or DDS file at `data`: how large its picture is, and how many bytes belong to it. Nothing: none starts there.
struct TextureSize { int width = 0, height = 0; size_t bytes = 0; };
std::optional<TextureSize> textureAt(const uint8_t* data, size_t n);
ImagePtr decodeBare(const Bare& what, const uint8_t* data, size_t n);
// `original` with `picture` in its place, all versions of it. Empty: as for `encodeLike`.
std::vector<uint8_t> encodeBare(const Bare& what, const uint8_t* original, size_t n, const Image& picture);

// A figure's place on a sheet. `turn`: it lies on its side there, turned clockwise (1) or the other way (-1). `w` and `h`
// are those of the place, not of the upright figure.
struct ArtPlace { int x = 0, y = 0, w = 0, h = 0, turn = 0; };
// The figure, upright. Null when the place is not on the sheet.
ImagePtr cutOut(const Image& sheet, ArtPlace place);
// Puts `picture` in the place of what is there: all of it, in the middle (`fill` false), or cut to fill the place.
bool putInto(Image& sheet, ArtPlace place, const Image& picture, bool fill);

// No side longer than `longest`; smaller pictures stay as they are.
ImagePtr shrunk(const ImagePtr& picture, int longest);

enum class Remix : uint8_t { Night, Grey, Comic, BigPixels, OtherColours };
bool remixNamed(const std::string& name, Remix& remix);   // "night", "grey", "comic", "big-pixels", "other-colors"
// Changes a picture that may be a sheet of figures: nothing grows, or it would show up on its neighbour.
void remix(Image& picture, Remix how);

} // namespace Hydrogen::Graphics
