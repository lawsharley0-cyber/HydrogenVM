// A game's picture files, for the game museum, the mod workshop and "Remix" (docs/PLAYER_FEATURES.md): read, change, and
// write again as the same kind of file and just as large, so that the game takes the new one for the old one.
#pragma once
#include "runtime/graphics/Graphics.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Hydrogen::Graphics {

// What `decodeImage` reads, and the files that games load straight into textures: PVR (versions 2 and 3, plain colours,
// PVRTC and ETC), PKM, and those packed as .gz or .ccz. Null: another kind, damaged, or more than `kLongestArt` a side.
ImagePtr decodeArt(const uint8_t* data, size_t n);
constexpr int kLongestArt = 4096;

// `picture` as the same kind of file as `original`. Empty if that kind can't be written (compressed textures) or the
// picture has another size. A JPEG needs the platform's writer.
std::vector<uint8_t> encodeLike(const uint8_t* original, size_t n, const Image& picture);
void setPlatformJpegEncoder(std::function<std::vector<uint8_t>(const Image&)> encoder);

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
