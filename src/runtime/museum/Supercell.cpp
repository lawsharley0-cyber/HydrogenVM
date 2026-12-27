// Supercell's .sc files: a row of pieces, each with its kind and its length. Some are textures, others say what is on them:
// shapes with their corners on the texture, clips made of shapes and of other clips, and the clips' names. See Museum.hpp.
#include "runtime/museum/Pieces.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <tuple>
#include <unordered_map>

namespace Hydrogen::Museum {
namespace {

using Graphics::Pixels;

uint32_t le16(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }
uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }

struct Tag { int kind; std::span<const uint8_t> in; size_t at; };

// The pieces from `at` on, up to the one that says it is the last. Empty as well when they don't fit, or are more than a game has.
std::vector<Tag> tags(std::span<const uint8_t> d, size_t at) {
    std::vector<Tag> all;
    while (at + 5 <= d.size()) {
        const uint32_t size = le32(&d[at + 1]);
        if (!d[at]) return size ? std::vector<Tag>{} : all;
        if (size > d.size() - at - 5 || all.size() >= 1'000'000) return {};
        all.push_back({d[at], d.subspan(at + 5, size), at + 5});
        at += 5 + size;
    }
    return at == d.size() ? all : std::vector<Tag>{};
}

struct Sheets {
    std::vector<Tag> tags;
    std::unordered_map<int, std::vector<std::string>> names;   // of clips
};
Sheets read(std::span<const uint8_t> d) {
    Sheets out;
    if (d.size() < 32) return out;
    // Where the textures have a file of their own, that one has nothing but them.
    if (out.tags = tags(d, 0); !out.tags.empty()) return out;
    // Else how many there are of everything and the names of what it shows come first.
    const size_t names = le16(&d[17]);
    size_t at = 19 + names * 2;
    for (size_t i = 0; i < names; ++i) {
        if (at >= d.size()) return out;
        const size_t n = d[at] == 255 ? 0 : d[at];
        if (n > d.size() - at - 1) return out;
        if (n) out.names[int(le16(&d[19 + i * 2]))].emplace_back(reinterpret_cast<const char*>(&d[at + 1]), n);
        at += 1 + n;
    }
    out.tags = tags(d, at);
    return out;
}

bool isTexture(int kind) { return kind == 1 || kind == 16 || kind == 19 || kind == 24 || kind == 27 || kind == 28 || kind == 29 || kind == 34; }

struct Size { int w = 0, h = 0; };
struct Place {
    int sheet = 0;
    Graphics::ArtPlace at;
    auto key() const { return std::tuple(sheet, at.x, at.y, at.w, at.h); }
};

// The parts of the textures that a shape is made of.
std::vector<Place> places(const Tag& shape, const std::vector<Size>& sizes) {
    std::vector<Place> all;
    for (const Tag& part : tags(shape.in, shape.kind == 18 ? 6 : 4)) {
        if (part.kind != 4 && part.kind != 17 && part.kind != 22) continue;
        const size_t head = part.kind == 4 ? 1 : 2;
        if (part.in.size() < head) continue;
        const size_t n = part.kind == 4 ? 4 : part.in[1];
        if (n < 3 || part.in.size() < head + n * 12 || part.in[0] >= sizes.size()) continue;
        const Size size = sizes[part.in[0]];
        const uint8_t *xy = &part.in[head], *uv = xy + n * 8;
        std::vector<double> y(n), u(n), v(n);
        double ys = 0, us = 0, vs = 0;
        for (size_t i = 0; i < n; ++i) {
            y[i] = int32_t(le32(xy + i * 8 + 4));
            u[i] = le16(uv + i * 4); v[i] = le16(uv + i * 4 + 2);
            if (part.kind == 22) { u[i] = std::round(u[i] * size.w / 65535); v[i] = std::round(v[i] * size.h / 65535); }
            ys += y[i] / double(n); us += u[i] / double(n); vs += v[i] / double(n);
        }
        const auto [left, right] = std::minmax_element(u.begin(), u.end());
        const auto [top, bottom] = std::minmax_element(v.begin(), v.end());
        // Plain colours are a point or a line of a texture that the game stretches.
        if (*right > size.w || *bottom > size.h || std::min(*right - *left, *bottom - *top) < 8) continue;
        // Down on the screen: down on the texture too, or to one side? A mirrored one is as good as the other.
        double along = 0, down = 0;
        for (size_t i = 0; i < n; ++i) { along += (y[i] - ys) * (u[i] - us); down += (y[i] - ys) * (v[i] - vs); }
        const int turn = std::abs(along) <= std::abs(down) ? 0 : along < 0 ? 1 : -1;
        all.push_back({int(part.in[0]), {int(*left), int(*top), int(*right - *left), int(*bottom - *top), turn}});
    }
    return all;
}

// What a clip shows, in the order it is written.
std::vector<int> children(const Tag& clip) {
    size_t at = 5;
    const auto d = clip.in;
    if (clip.kind != 3 && clip.kind != 14) {   // how each part moves, step by step
        if (d.size() < 9) return {};
        const uint64_t steps = le32(&d[5]);
        if (steps * 6 > d.size() - 9) return {};
        at = 9 + size_t(steps) * 6;
    }
    if (d.size() < at + 2) return {};
    const size_t n = le16(&d[at]);
    if (n * 2 > d.size() - at - 2) return {};
    std::vector<int> all;
    for (size_t i = 0; i < n; ++i) all.push_back(int(le16(&d[at + 2 + i * 2])));
    return all;
}

// "archer1_run1_1" and "archer1_idle1_2" both show it: it is "archer1".
std::string common(const std::string& a, const std::string& b) {
    size_t n = 0;
    while (n < a.size() && n < b.size() && a[n] == b[n]) ++n;
    if (n == a.size() && n == b.size()) return a;
    const auto ends = [n](const std::string& s) { return n == s.size() || s[n] == '_'; };
    if (ends(a) && ends(b)) return a.substr(0, n);
    const size_t last = n ? a.rfind('_', n - 1) : std::string::npos;
    return last == std::string::npos ? "" : a.substr(0, last);
}

// The figures on each texture.
std::vector<std::vector<Figure>> figures(const Sheets& all, const std::vector<Size>& sizes, const std::string& fallback) {
    std::unordered_map<int, std::vector<Place>> shapes;
    std::unordered_map<int, std::vector<int>> clips;
    std::vector<int> order;
    for (const Tag& tag : all.tags) {
        if (tag.in.size() < 5) continue;
        const int id = int(le16(tag.in.data()));
        if (tag.kind == 2 || tag.kind == 18) { if (shapes.insert_or_assign(id, places(tag, sizes)).second) order.push_back(id); }
        else if (tag.kind == 3 || tag.kind == 10 || tag.kind == 12 || tag.kind == 14 || tag.kind == 35) clips[id] = children(tag);
    }
    // Each shape's name: what all named clips that show it have in common.
    std::unordered_map<int, std::string> named;
    size_t steps = 0;   // what a file may ask for in all: it is over in a moment
    for (const auto& [clip, names] : std::map(all.names.begin(), all.names.end())) {
        std::string own = names.front();
        for (const auto& name : names) own = common(own, name);
        std::set<int> seen{clip};
        std::vector<int> open{clip};
        while (!open.empty() && ++steps < 8'000'000) {
            const int one = open.back();
            open.pop_back();
            if (shapes.contains(one)) {
                const auto [it, isNew] = named.try_emplace(one, own);
                if (!isNew) it->second = common(it->second, own);
            }
            if (const auto it = clips.find(one); it != clips.end()) {
                steps += it->second.size();
                for (const int child : it->second) if (seen.insert(child).second) open.push_back(child);
            }
        }
    }
    std::vector<std::vector<Figure>> out(sizes.size());
    std::map<decltype(Place{}.key()), size_t> known;
    for (const int shape : order) for (const Place& place : shapes[shape]) {
        auto& sheet = out[size_t(place.sheet)];
        const auto it = named.find(shape);
        const std::string name = it == named.end() ? "" : it->second;
        if (const auto old = known.find(place.key()); old == known.end()) {
            if (known.size() >= kMostFigures) continue;
            known.emplace(place.key(), sheet.size());
            sheet.push_back({name, place.at});
        } else if (!name.empty()) { auto& before = sheet[old->second].name; before = before.empty() ? name : common(before, name); }
    }
    // Several of one name are numbered.
    std::unordered_map<std::string, std::pair<int, int>> times;   // how often, and how many of them have theirs
    for (auto& sheet : out) for (auto& figure : sheet) {
        if (figure.name.empty()) figure.name = fallback;
        ++times[figure.name].first;
    }
    for (auto& sheet : out) for (auto& figure : sheet) if (auto& [all, last] = times[figure.name]; all > 1) figure.name += "_" + std::to_string(++last);
    return out;
}

std::string without(const std::string& s, const std::string& end) { return s.size() > end.size() && s.ends_with(end) ? s.substr(0, s.size() - end.size()) : ""; }

} // namespace

void supercell(const std::string& path, const std::string& file, bool hasRoom, Look& look) {
    // Each is in memory as a whole, and several files are looked through at a time: the large ones one after the other.
    static std::mutex mutex;
    std::unique_lock large(mutex, std::defer_lock);
    const auto isLarge = [](const std::string& p) { return packedIn(p) > 32u << 20; };
    if (isLarge(path)) large.lock();
    auto in = open(path, Wrap::Supercell);
    if (!in) return;
    auto all = read(in->all());
    std::vector<Size> sizes;
    std::vector<std::optional<size_t>> found;   // where in `look`
    for (const Tag& tag : all.tags) {
        if (!isTexture(tag.kind) || tag.in.size() < 5) continue;
        const uint8_t* p = tag.in.data();
        const uint32_t w = le16(p + 1), h = le16(p + 3);
        const Pixels pixels = p[0] < 2 ? Pixels::Rgba8888 : p[0] == 2 ? Pixels::Rgba4444 : p[0] == 3 ? Pixels::Rgba5551 : p[0] == 4 ? Pixels::Rgb565
                              : p[0] == 6 ? Pixels::GreyAlpha : p[0] == 10 ? Pixels::Grey : Pixels::None;
        const Piece piece{Wrap::Supercell, Piece::How::Pixels, int(pixels), int(w), int(h), (tag.kind == 27 || tag.kind == 28 || tag.kind == 29) ? 8 : 0, tag.at + 5, tag.in.size() - 5};
        const size_t whole = Graphics::sizeOf(piece.bare());
        sizes.emplace_back();   // no figure lies on a texture that can't be shown, so none counts there
        found.emplace_back();
        if (!whole || whole > piece.size || std::min(w, h) < 8 || look.found.size() >= kMost) continue;
        Found one;
        one.file = file;
        one.piece = piece.text();
        one.type = "texture";
        one.bytes = piece.size;
        one.width = int(w); one.height = int(h);
        one.isFixed = true;   // the file would have to be packed anew
        sizes.back() = {int(w), int(h)};
        found.back() = look.found.size();
        look.found.push_back(std::move(one));
    }
    if (!hasRoom || std::none_of(found.begin(), found.end(), [](const auto& f) { return f.has_value(); })) return;
    const std::string stem = path.substr(0, path.size() - std::min<size_t>(path.size(), 3));   // without ".sc"
    const size_t slash = stem.rfind('/');
    std::string name = slash == std::string::npos ? stem : stem.substr(slash + 1);
    if (const auto own = without(name, "_tex"); !own.empty()) name = own;
    // What it says itself, and then its memory goes. A file beside it that knows any counts more.
    auto on = figures(all, sizes, name);
    all = {};
    in = nullptr;
    for (const char* end : {"_highres_tex", "_tex"}) if (const auto own = without(stem, end); !own.empty()) {
        if (!large.owns_lock() && isLarge(own + ".sc")) large.lock();
        const auto beside = open(own + ".sc", Wrap::Supercell);
        if (!beside) continue;
        auto more = figures(read(beside->all()), sizes, name);
        if (std::all_of(more.begin(), more.end(), [](const auto& f) { return f.empty(); })) continue;
        on = std::move(more);
        break;
    }
    for (size_t i = 0; i < found.size(); ++i) if (found[i]) look.found[*found[i]].figures = std::move(on[i]);
}

} // namespace Hydrogen::Museum
