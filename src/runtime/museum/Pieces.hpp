// Between the parts of the museum: how a file is read, and what a piece of one is. See Museum.hpp.
#pragma once
#include "runtime/museum/Museum.hpp"

#include <deque>
#include <optional>
#include <unordered_map>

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
    virtual uint64_t unpackedSoFar() const { return 0; }                       // bytes, those that were let go again too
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

// How much a file may ask for before the search in it ends. What is really there is read once, so it always gets by; damaged
// or made for it, a file can say the same few bytes belong to thousands of things, which would then all be read.
class Steps {
public:
    explicit Steps(uint64_t left) : left_(left) {}
    static Steps of(uint64_t size) { return Steps(size * 4 + (1u << 20)); }
    // false: that was too much, and all that follows is too.
    bool take(uint64_t n = 1) { if (n > left_) { left_ = 0; return false; } left_ -= n; return true; }
    bool isOver() const { return !left_; }
private:
    uint64_t left_;
};

// Of one game. The museum has room for the first ones; more is nothing that anybody looks through.
constexpr size_t kMost = 20000, kMostFigures = 100000;
// Which of Unity's figures lie on a texture that was found is known at the end. Until then all of them are kept, in at most
// this many bytes: there is room for several hundred thousand.
constexpr size_t kMostWaiting = 48u << 20;
// A piece is in memory as a whole while it is looked at, and so is what a file unpacks to. More than this is none of such a game's.
constexpr uint64_t kMostUnpacked = 160ull << 20;

// An ordinary file that starts at `d`, and how long it is there.
struct Measured {
    Found::Kind kind = Found::Kind::Picture;
    const char* type = "";
    uint64_t bytes = 0;
    int width = 0, height = 0;
    double seconds = 0;
};
std::optional<Measured> measure(std::span<const uint8_t> d, Steps& steps);
inline std::optional<Measured> measure(std::span<const uint8_t> d) { Steps steps = Steps::of(d.size()); return measure(d, steps); }
// The frames of an .mp3 that stand at round places with nothing between them, one right after the other.
std::vector<uint8_t> mp3Without(std::span<const uint8_t> d, double& seconds);

// One file each. `found` gets what is in it.
struct Bank { std::vector<Found> found; int unread = 0; uint64_t bytes = 0; };
std::optional<Bank> soundBank(std::span<const uint8_t> d, uint64_t at, const std::string& file, Wrap wrap, Steps& steps);   // FMOD's

// How long what is packed in an .sc file is. 0: nothing is packed there, and it is read as it is.
uint64_t packedIn(const std::string& path);
// Supercell's .sc: textures, and which figures lie on them if there is room for any.
void supercell(const std::string& path, const std::string& file, bool hasRoom, Look& look);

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
    struct Sprite { std::string name; int64_t id = 0; uint32_t file = 0, bundle = 0; float x = 0, y = 0, w = 0, h = 0; bool isElsewhere = false; };   // `file`, `bundle`: which of `places_`
    uint32_t placeOf(const std::string& path);
    bool assets(Contents& in, uint64_t from, uint64_t size, const std::string& file, const std::string& name, Wrap wrap);
    std::string folder_;
    bool hasAny_ = false;
    Look look_;
    std::vector<Texture> textures_;
    std::deque<Sprite> sprites_;
    size_t waiting_ = 0;   // bytes of them
    std::vector<std::string> places_;
    std::unordered_map<std::string, uint32_t> placed_;
    std::vector<Contents::File> files_;   // in the bundle that is being read
};

} // namespace Hydrogen::Museum
