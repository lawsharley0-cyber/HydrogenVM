// What lies inside a game's larger files, for the game museum, the mod workshop and "Remix" (docs/PLAYER_FEATURES.md):
// pictures and sounds in Unity's files, in archives, in sound banks, in Supercell's files, and ordinary ones that lie
// somewhere in a file of the game's own kind.
//
// Everything here is only read. A change is a list of bytes to write over a copy of the file. It never makes the file longer
// or moves anything in it, so the game's own lists of what lies where stay right.
#pragma once
#include "runtime/graphics/ArtFile.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Hydrogen::Museum {

struct Figure { std::string name; Graphics::ArtPlace place; };

struct Found {
    enum class Kind : uint8_t { Picture, Sound, List };   // `List`: may say which figures lie on a picture
    Kind kind = Kind::Picture;
    std::string file;     // below the game's folder
    std::string piece;    // where in it, for the functions below. Empty: it is the file itself, under a name that doesn't say so
    std::string name;     // its makers' name for it, or empty
    std::string type;     // "png", "mp3", "wav" …; "texture" for bare pixels
    uint64_t bytes = 0;
    int width = 0, height = 0;
    double seconds = 0;
    bool isFixed = false;   // it can be looked at, but not changed
    std::vector<Figure> figures;
};

struct Look {
    std::vector<Found> found;
    int unread = 0;   // sounds that are there, but in a packing that can't be read here
};
// `files`: paths below `folder`, of files that are no pictures or sounds by their own names.
Look look(const std::string& folder, const std::vector<std::string>& files);

Graphics::ImagePtr picture(const std::string& path, const std::string& piece);
// A piece as a file of its own. Empty also when it is longer than `most`, and then it isn't unpacked any further.
std::vector<uint8_t> file(const std::string& path, const std::string& piece, size_t most = SIZE_MAX);
// The two above keep what they unpacked last, up to 160 MB, for the next piece of the same file. This lets it go.
void forget();

struct Patch { uint64_t at = 0; std::vector<uint8_t> bytes; };
// Empty: this one can't be changed, or `sound` is not of the kind that has to lie there.
std::vector<Patch> put(const std::string& path, const std::string& piece, const Graphics::Image& picture);
std::vector<Patch> put(const std::string& path, const std::string& piece, std::span<const uint8_t> sound);
// Every place that `put` may write to for this piece, with what lies there now: the way back, taken from the untouched file.
std::vector<Patch> asItIs(const std::string& path, const std::string& piece);

} // namespace Hydrogen::Museum
