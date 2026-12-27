// Between the parts of the museum: how a file is read, and what a piece of one is. See Museum.hpp.
#pragma once
#include "runtime/museum/Museum.hpp"

#include <optional>

namespace Hydrogen::Museum {

// The bytes of a file, or what is packed in it.
class Contents {
public:
    virtual ~Contents() = default;
    virtual uint64_t size() const = 0;
    virtual bool read(uint64_t at, size_t n, std::vector<uint8_t>& out) = 0;   // false: not all of it is there
    virtual std::span<const uint8_t> all() const { return {}; }                // when it lies in memory anyway
    struct File { std::string name; uint64_t at = 0, size = 0; };
    virtual std::vector<File> files() { return {}; }                           // in a bundle
    // Where in the file itself this part lies, if it does as it is.
    virtual std::optional<uint64_t> plainAt(uint64_t, uint64_t) const { return std::nullopt; }
    std::vector<uint8_t> some(uint64_t at, size_t n) {   // as much as there is
        std::vector<uint8_t> out;
        if (at < size()) read(at, size_t(std::min<uint64_t>(n, size() - at)), out);
        return out;
    }
};

// What the numbers of a piece count from.
enum class Wrap : char {
    None = '-',
    Joined = 'j',      // Unity cuts large files into "x.split0", "x.split1" …: all of them, one after the other
    Supercell = 's',   // what is packed in an .sc file
    Bundle = 'b',      // what is packed in a bundle of Unity's
};
std::unique_ptr<Contents> open(const std::string& path, Wrap wrap);

enum class Samples : int { Pcm16 = 1, Pcm8 = 2, Ima = 3, PaddedMp3 = 4 };

struct Piece {
    enum class How : char {
        File = 'f',      // a file
        Entry = 'z',     // a file in a .zip; `a`: how it is packed there
        Pixels = 'p',    // `a`: which (Graphics::Pixels), `b` x `c`, `d`: 1 smaller versions follow, 2 the last row first, 8 in squares of 32
        Samples = 'w',   // `a`: which, `b` a second, `c` channels
    };
    Wrap wrap = Wrap::None;
    How how = How::File;
    int a = 0, b = 0, c = 0, d = 0;
    uint64_t at = 0, size = 0;
    std::string text() const;
    static std::optional<Piece> read(const std::string& text);
    Graphics::Bare bare() const { return {b, c, Graphics::Pixels(a), bool(d & 1)}; }
};

// An ordinary file that starts at `d`, and how long it is there.
struct Measured {
    Found::Kind kind = Found::Kind::Picture;
    const char* type = "";
    uint64_t bytes = 0;
    int width = 0, height = 0;
    double seconds = 0;
};
std::optional<Measured> measure(std::span<const uint8_t> d);
// The frames of an .mp3 that stand at round places with nothing between them, one right after the other.
std::vector<uint8_t> mp3Without(std::span<const uint8_t> d, double& seconds);

// One file each. `found` gets what is in it.
struct Bank { std::vector<Found> found; int unread = 0; uint64_t bytes = 0; };
std::optional<Bank> soundBank(std::span<const uint8_t> d, uint64_t at, const std::string& file, Wrap wrap);   // FMOD's

// Supercell's .sc: textures, and which figures lie on them.
void supercell(const std::string& path, const std::string& file, Look& look);

// Unity's: a figure can lie on a texture of another file, so they are put together at the end.
class Unity {
public:
    explicit Unity(std::string folder) : folder_(std::move(folder)) {}
    // Whether it is one of Unity's.
    bool add(const std::string& file);
    Look finish();
    bool hasAny() const { return hasAny_; }
private:
    // `bundle`: the one that `file` lies in, or nothing. `isElsewhere`: its texture is in another file.
    struct Texture { std::string file, bundle; int64_t id = 0; size_t index = 0; };
    struct Sprite { std::string file, bundle; int64_t id = 0; bool isElsewhere = false; std::string name; float x = 0, y = 0, w = 0, h = 0; };
    bool assets(Contents& in, uint64_t from, uint64_t size, const std::string& file, const std::string& name, Wrap wrap);
    std::string folder_;
    bool hasAny_ = false;
    Look look_;
    std::vector<Texture> textures_;
    std::vector<Sprite> sprites_;
    std::vector<Contents::File> files_;   // in the bundle that is being read
};

} // namespace Hydrogen::Museum
