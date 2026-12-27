// Unity's files: "mainData", "level0", "sharedassets0.assets", "resources.assets" and bundles. Each begins with a list of the
// objects in it; textures and sounds are such objects, with their data behind them or in a file beside it (.resS, .resource).
//
// The layout of an object changes with nearly every version of Unity. Textures and sounds are therefore found from the end:
// there lies the data with its length in front, or the name of the file that has it. Only what fits to the byte is taken,
// together with what a version puts behind it: that no other file has the data, or the text's old path.
// Figures ("sprites") are read field by field, and must lie on their texture. See Pieces.hpp.
#include "runtime/museum/Pieces.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <sys/stat.h>
#include <tuple>

namespace Hydrogen::Museum {
namespace {

using Graphics::Pixels;

// Reads on from a place, in either order of bytes. After a read too far, everything is 0 and `ok` is false.
class Reader {
public:
    Reader(std::span<const uint8_t> d, bool big) : d_(d), big_(big) {}
    size_t at = 0;
    bool ok = true;
    bool has(uint64_t n) const { return ok && at <= d_.size() && n <= d_.size() - at; }
    uint64_t number(int bytes) {
        if (!has(uint64_t(bytes))) { ok = false; return 0; }
        uint64_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= uint64_t(d_[at + size_t(i)]) << (8 * (big_ ? bytes - 1 - i : i));
        at += size_t(bytes);
        return v;
    }
    uint32_t u32() { return uint32_t(number(4)); }
    int32_t i32() { return int32_t(u32()); }
    float real() { return std::bit_cast<float>(u32()); }
    void skip(uint64_t n) { if (has(n)) at += size_t(n); else ok = false; }
    void align() { at = (at + 3) / 4 * 4; }
    std::string text(size_t most = 512) {   // up to a 0
        std::string s;
        while (has(1) && d_[at]) { if (s.size() < most) s.push_back(char(d_[at])); ++at; }
        skip(1);
        return s;
    }
    std::string counted(size_t most = 512) {   // its length first, then filled up to four
        const uint32_t n = u32();
        if (n > most || !has(n)) { ok = false; return {}; }
        std::string s(d_.begin() + std::ptrdiff_t(at), d_.begin() + std::ptrdiff_t(at + n));
        at += n;
        align();
        return s;
    }
    void list(uint32_t each) { const uint32_t n = u32(); skip(uint64_t(n) * each); }
    void big(bool v) { big_ = v; }
private:
    std::span<const uint8_t> d_;
    bool big_;
};

struct Version {
    int a = 0, b = 0, c = 0;
    bool from(int x, int y = 0, int z = 0) const { return std::array{a, b, c} >= std::array{x, y, z}; }
};
Version versionOf(const std::string& text) {
    Version v;
    std::sscanf(text.c_str(), "%d.%d.%d", &v.a, &v.b, &v.c);
    return v;
}

Pixels pixelsOf(uint32_t format) {
    switch (format) {
        case 1: return Pixels::Alpha;
        case 2: return Pixels::Argb4444;
        case 3: return Pixels::Rgb888;
        case 4: return Pixels::Rgba8888;
        case 5: return Pixels::Argb8888;
        case 7: return Pixels::Rgb565;
        case 10: return Pixels::Dxt1;
        case 12: return Pixels::Dxt5;
        case 13: return Pixels::Rgba4444;
        case 14: return Pixels::Bgra8888;
        case 30: return Pixels::Pvrtc2;
        case 31: return Pixels::Pvrtc2Alpha;
        case 32: return Pixels::Pvrtc4;
        case 33: return Pixels::Pvrtc4Alpha;
        case 34: return Pixels::Etc1;
        case 35: return Pixels::Atc;
        case 36: return Pixels::AtcAlpha;
        case 45: return Pixels::Etc2;
        case 46: return Pixels::Etc2Holes;
        case 47: return Pixels::Etc2Alpha;
        default: return Pixels::None;
    }
}
bool canWrite(Pixels p) { return p != Pixels::None && p != Pixels::Atc && p != Pixels::AtcAlpha && p != Pixels::Etc2Holes; }

struct Object { int64_t id = 0; uint64_t at = 0; uint32_t size = 0; int kind = 0; };
struct Head { bool big = false; Version version; std::vector<Object> objects; std::vector<std::string> others; };

void skipTree(Reader& r, uint32_t version) {
    if (version >= 12 || version == 10) {
        const uint32_t nodes = r.u32(), names = r.u32();
        r.skip(uint64_t(nodes) * (version >= 19 ? 32 : 24) + names);
        return;
    }
    // Each node names itself and says how many follow below it.
    for (uint64_t left = 1; left && r.ok; --left) {
        r.text(); r.text();
        r.skip(version == 2 ? 24 : version == 3 ? 16 : 20);   // size, (count,) place, whether it is a list, version, flags
        left += r.u32();
        if (left > 100000) r.ok = false;
    }
}

std::optional<Head> headOf(Contents& in, uint64_t from, uint64_t size) {
    const auto start = in.some(from, 48);
    if (size < 64 || start.size() < 48) return std::nullopt;
    Reader r(start, true);
    uint64_t listSize = r.u32(), whole = r.u32();
    const uint32_t version = r.u32();
    uint64_t data = r.u32();
    // Every format from 2010 to 2022. The numbers must fit the file.
    if (version < 6 || version > 22) return std::nullopt;
    Head head;
    uint64_t at = 16;
    if (version >= 9) { head.big = start[16]; if (start[16] > 1) return std::nullopt; at = 20; }
    if (version >= 22) {
        r.at = 20;
        listSize = r.u32(); whole = r.number(8); data = r.number(8);
        at = 48;
    }
    if (whole > size || whole < 64 || data > whole || !listSize || listSize > whole || listSize > 64u << 20) return std::nullopt;
    if (version < 9) {
        at = whole - listSize;
        const auto order = in.some(from + at, 1);
        if (order.empty() || order[0] > 1) return std::nullopt;
        head.big = order[0];
        ++at;
        --listSize;
    }
    std::vector<uint8_t> list;
    if (!in.read(from + at, size_t(std::min(listSize, whole - at)), list)) return std::nullopt;
    Reader l(list, head.big);
    // Places are rounded up counting from the start of the file.
    const auto align = [&] { l.at = size_t((at + l.at + 3) / 4 * 4 - at); };
    if (version >= 7) head.version = versionOf(l.text());
    if (version >= 8) l.u32();   // the kind of phone
    const bool trees = version >= 13 ? l.number(1) != 0 : true;
    const uint32_t kinds = l.u32();
    if (kinds > 20000) return std::nullopt;
    std::vector<int> kindOf;
    for (uint32_t i = 0; i < kinds && l.ok; ++i) {
        const int kind = l.i32();
        kindOf.push_back(kind);
        if (version >= 16) l.skip(1);
        if (version >= 17) l.skip(2);
        if (version >= 13) l.skip((version < 16 ? kind < 0 : kind == 114) ? 32 : 16);
        if (!trees) continue;
        skipTree(l, version);
        if (version >= 21) l.list(4);
    }
    const bool longIds = version >= 7 && version < 14 && l.u32();
    const uint32_t count = l.u32();
    if (!l.ok || count > list.size() / 12) return std::nullopt;
    head.objects.reserve(count);
    for (uint32_t i = 0; i < count && l.ok; ++i) {
        Object o;
        if (version >= 14) { align(); o.id = int64_t(l.number(8)); }
        else o.id = longIds ? int64_t(l.number(8)) : l.i32();
        o.at = data + (version >= 22 ? l.number(8) : l.u32());
        o.size = l.u32();
        const uint32_t kind = l.u32();
        if (version < 16) { o.kind = int(l.number(2)); l.skip(2); }   // then whether it is gone, or which script
        else { if (kind >= kindOf.size()) return std::nullopt; o.kind = kindOf[kind]; if (version == 16) l.skip(2); }
        if (version == 15 || version == 16) l.skip(1);
        if (o.at > whole || o.size > whole - o.at) return std::nullopt;
        head.objects.push_back(o);
    }
    if (version >= 11) {
        const uint32_t scripts = l.u32();
        for (uint32_t i = 0; i < scripts && l.ok; ++i) { l.u32(); if (version >= 14) { align(); l.skip(8); } else l.u32(); }
    }
    const uint32_t others = l.u32();
    for (uint32_t i = 0; i < others && i < 4096 && l.ok; ++i) { l.text(); l.skip(20); head.others.push_back(l.text()); }
    if (!l.ok && !head.others.empty()) head.others.pop_back();
    return head;
}

std::string lower(std::string s) { for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }
std::string lastPart(const std::string& path) { const size_t slash = path.rfind('/'); return slash == std::string::npos ? path : path.substr(slash + 1); }
std::string beside(const std::string& path, const std::string& name) { const size_t slash = path.rfind('/'); return slash == std::string::npos ? name : path.substr(0, slash + 1) + name; }

// The rectangle that a sprite takes on its texture, from below, and which texture.
struct Sprite { std::string name; int32_t file = 0; int64_t id = 0; float x = 0, y = 0, w = 0, h = 0; };
std::optional<Sprite> spriteOf(std::span<const uint8_t> d, bool big, Version v) {
    Reader r(d, big);
    Sprite s;
    s.name = r.counted();
    r.skip(24);                           // rectangle, offset
    if (v.from(4, 5)) r.skip(16);         // border
    r.skip(4);                            // pixels to units
    if (v.from(5, 4, 2)) r.skip(8);       // middle
    r.skip(4);                            // extrude
    if (v.from(5, 3)) r.skip(4);          // whether it is a polygon
    const uint32_t reference = v.a >= 5 ? 12 : 8;
    if (v.from(2017)) {
        r.skip(24);                       // its key
        const uint32_t tags = r.u32();
        for (uint32_t i = 0; i < tags && r.ok; ++i) r.counted();
        r.skip(reference);                // the atlas that a build may have put it on
    }
    s.file = r.i32();
    s.id = v.a >= 5 ? int64_t(r.number(8)) : r.i32();
    if (v.from(5, 2)) r.skip(reference);  // a texture for its alpha
    if (v.from(2019)) { const uint32_t more = r.u32(); for (uint32_t i = 0; i < more && r.ok; ++i) { r.skip(12); r.counted(); } }
    if (v.from(5, 6)) {
        r.list(v.from(2017, 3) ? 48 : 44);   // its meshes
        r.list(1); r.align();
        if (!v.from(2018)) r.skip(4);
        r.skip(4);
        r.list(4);
        r.list(1); r.align();
        if (v.from(2018)) r.list(64);
        if (v.from(2018) && !v.from(2018, 2)) r.list(32);
    } else {
        r.list(v.from(4, 5) ? 12 : 20);
        r.list(2); r.align();
    }
    s.x = r.real(); s.y = r.real(); s.w = r.real(); s.h = r.real();
    if (!r.ok) return std::nullopt;
    for (const float f : {s.x, s.y, s.w, s.h}) if (!std::isfinite(f) || f < 0 || f > 16384) return std::nullopt;
    return s.w >= 1 && s.h >= 1 ? std::optional(s) : std::nullopt;
}

} // namespace

bool Unity::assets(Contents& in, uint64_t from, uint64_t size, const std::string& file, const std::string& name, Wrap wrap) {
    const auto head = headOf(in, from, size);
    if (!head) return false;
    // Another file of the same game, or of the same bundle, that data lies in.
    struct Source { std::string file; Wrap wrap; uint64_t from = 0, size = 0; std::unique_ptr<Contents> own; Contents* in = nullptr; Steps steps = Steps::of(0); };
    std::map<std::string, Source> sources;
    const auto source = [&](const std::string& said) -> Source* {
        if (const auto it = sources.find(said); it != sources.end()) return &it->second;
        if (sources.size() >= 64) return nullptr;   // one or two are usual
        Source one{file, wrap, 0, 0, nullptr, nullptr};
        const std::string last = lastPart(said);
        for (const auto& other : files_) if (wrap == Wrap::Bundle && lower(other.name) == lower(last)) { one.from = other.at; one.size = other.size; one.in = &in; }
        if (!one.in) {
            one.file = beside(file, last);
            one.wrap = Wrap::None;
            one.own = open(folder_ + "/" + one.file, Wrap::None);
            one.in = one.own.get();
            one.size = one.in ? one.in->size() : 0;
        }
        one.steps = Steps::of(one.size);
        return &sources.emplace(said, std::move(one)).first->second;
    };
    const std::string key = lower(wrap == Wrap::Bundle ? name : file.size() > 7 && wrap == Wrap::Joined ? file.substr(0, file.size() - 7) : file);
    std::vector<uint8_t> d;
    Steps steps = Steps::of(size);   // bytes read here: many objects may say they are the same ones
    for (const Object& o : head->objects) {
        if (o.kind != 28 && o.kind != 83 && o.kind != 213 && o.kind != 49) continue;
        const uint64_t start = from + o.at, most = std::min<uint64_t>(o.size, o.kind == 213 ? 1u << 20 : 1536);
        if (o.kind != 213 && look_.found.size() >= kMost) continue;
        if (!steps.take(most) || in.unpackedSoFar() > in.size() * 8 + (64u << 20)) break;
        if (!in.read(start, size_t(most), d)) continue;
        if (o.kind == 213) {
            if (waiting_ >= kMostWaiting) continue;
            if (auto s = spriteOf(d, head->big, head->version)) {
                std::string on = key, bundle = wrap == Wrap::Bundle ? file : "";
                if (s->file > 0) {
                    if (size_t(s->file) > head->others.size()) continue;
                    const std::string& other = head->others[size_t(s->file) - 1];
                    on = lower(wrap == Wrap::Bundle ? lastPart(other) : beside(file, lastPart(other)));
                }
                waiting_ += sizeof(Sprite) + s->name.size();
                sprites_.push_back({std::move(s->name), s->id, placeOf(on), placeOf(bundle), s->x, s->y, s->w, s->h, s->file > 0});
            }
            continue;
        }
        Reader r(d, head->big);
        Found found;
        found.name = r.counted();
        if (!r.ok) continue;
        // Where the data lies: here, with its length before it and nothing behind it, or in a file that is named at the end.
        std::optional<Piece> piece;
        Source* where = nullptr;
        Source here{file, wrap, from, size, nullptr, &in};
        const auto embedded = [&](size_t least, uint64_t behind) {
            for (size_t p = least; p + 4 <= d.size() && p < least + 200; p += 4) {
                r.at = p;
                const uint32_t n = r.u32();
                const uint64_t end = p + 4 + (uint64_t(n) + 3) / 4 * 4;
                // A few bytes are never it, but may well be another field that happens to fit.
                if (n < 32 || end + behind != (uint64_t(o.size) + 3) / 4 * 4) continue;
                const auto rest = in.some(start + end, size_t(behind));
                if (rest.size() != behind || std::any_of(rest.begin(), rest.end(), [](uint8_t b) { return b != 0; })) continue;
                piece = Piece{wrap, Piece::How::File, 0, 0, 0, 0, start + p + 4, n};
                where = &here;
                return true;
            }
            return false;
        };
        const auto elsewhere = [&](const std::string& said, uint64_t at, uint64_t n) {
            Source* s = source(said);
            if (!s || !s->in || !n || at > s->size || n > s->size - at) return false;
            piece = Piece{s->wrap, Piece::How::File, 0, 0, 0, 0, s->from + at, n};
            where = s;
            return true;
        };
        const size_t after = r.at;
        if (o.kind == 28) {
            // From 2017.3 on, another format may be named first.
            size_t place = after;
            if (head->version.from(2017, 3)) place += 8;
            r.at = place;
            const uint32_t width = r.u32(), height = r.u32(), said = r.u32();
            if (head->version.from(2020)) r.skip(4);   // how many versions a build left out
            const uint32_t format = r.u32();
            const Pixels pixels = pixelsOf(format);
            if (!r.ok || pixels == Pixels::None || width < 8 || height < 8 || width > 4096 || height > 4096) continue;
            const size_t rest = r.at;
            if (!embedded(rest, head->version.from(2020) ? 16 : head->version.from(5, 3) ? 12 : 0)) {
                // Nothing here: its place, its size and its file's name are the last things.
                for (size_t p = rest; p + 16 <= d.size() && !piece; p += 4) {
                    for (const int wide : {4, 8}) {
                        Reader q(d, head->big);
                        q.at = p;
                        if (q.u32()) break;   // the length of what lies here
                        const uint64_t at = q.number(wide), n = q.u32();
                        const std::string path = q.counted(300);
                        if (q.ok && !path.empty() && q.at == (size_t(o.size) + 3) / 4 * 4 && elsewhere(path, at, n)) break;
                    }
                }
            }
            if (!piece) continue;
            piece->how = Piece::How::Pixels;
            piece->a = int(pixels); piece->b = int(width); piece->c = int(height);
            const uint64_t one = Graphics::sizeOf(piece->bare());
            if (!one || one > piece->size) continue;
            // It and its smaller versions. What a file says to be behind them is nothing to be read.
            piece->size = std::min(piece->size, one * 2 + 1024);
            piece->d = 2 | (std::min<uint64_t>(said ? said : piece->size, piece->size) > one ? 1 : 0);
            found.kind = Found::Kind::Picture;
            found.type = "texture";
            found.width = int(width); found.height = int(height);
            found.isFixed = !canWrite(pixels);
        } else if (o.kind == 83) {
            if (!embedded(after, 0)) {
                if (head->version.a < 5) {
                    // Its size, then where it lies in the file that has this one's name.
                    r.at = (size_t(o.size) + 3) / 4 * 4 - 8;
                    if (o.size > d.size() || r.at < after) continue;
                    const uint32_t n = r.u32(), at = r.u32();
                    if (!elsewhere((wrap == Wrap::Joined ? lastPart(file).substr(0, lastPart(file).size() - 7) : lastPart(name)) + ".resS", at, n)) continue;
                } else {
                    for (size_t p = after; p + 24 <= d.size() && !piece; p += 4) {
                        Reader q(d, head->big);
                        q.at = p;
                        const std::string path = q.counted(300);
                        const uint64_t at = q.number(8), n = q.number(8);
                        if (q.ok && path.size() > 3 && q.at + 4 == (size_t(o.size) + 3) / 4 * 4) elsewhere(path, at, n);
                    }
                }
            }
            if (!piece) continue;
            std::vector<uint8_t> data;
            if (piece->size > 128u << 20 || !(where == &here ? steps : where->steps).take(piece->size) || !where->in->read(piece->at, size_t(piece->size), data)) continue;
            Steps inside = Steps::of(data.size());
            if (auto bank = soundBank(data, piece->at, where->file, where->wrap, inside)) {
                look_.unread += bank->unread;
                for (Found& one : bank->found) {
                    if (bank->found.size() == 1 || one.name.empty()) one.name = found.name;
                    auto part = Piece::read(one.piece);
                    if (!part) continue;
                    if (const auto at = where->in->plainAt(part->at, part->size); at && part->wrap == Wrap::Bundle) { part->at = *at; part->wrap = Wrap::None; }
                    one.isFixed = one.isFixed || part->wrap != Wrap::None;
                    one.piece = part->text();
                    look_.found.push_back(std::move(one));
                }
                continue;
            }
            const auto measured = measure(data);
            if (!measured || measured->kind != Found::Kind::Sound) { ++look_.unread; continue; }
            found.kind = Found::Kind::Sound;
            found.type = measured->type;
            found.seconds = measured->seconds;
        } else {
            // Text: also what a game reads with code of its own, such as pictures.
            if (!embedded(after, head->version.from(2017) ? 0 : 4) && !embedded(after, 0)) continue;
            const auto start16 = in.some(piece->at, 16);
            if (start16.size() < 16 || !std::strchr("\x89\xFFGROcFI", start16[0]) || !start16[0]) continue;
            std::vector<uint8_t> data;
            if (piece->size > 64u << 20 || !steps.take(piece->size) || !in.read(piece->at, size_t(piece->size), data)) continue;
            const auto measured = measure(data);
            if (!measured) continue;
            found.kind = measured->kind;
            found.type = measured->type;
            found.width = measured->width; found.height = measured->height; found.seconds = measured->seconds;
        }
        found.file = where->file;
        found.bytes = piece->size;
        if (where->wrap == Wrap::Joined) {
            // In one of the parts alone, it is a piece of that part.
            uint64_t before = 0;
            const std::string stem = where->file.substr(0, where->file.size() - 1);
            for (int i = 0;; ++i) {
                struct stat st{};
                if (::stat((folder_ + "/" + stem + std::to_string(i)).c_str(), &st)) break;
                if (piece->at >= before && piece->at + piece->size <= before + uint64_t(st.st_size)) {
                    piece->at -= before;
                    piece->wrap = Wrap::None;
                    found.file = stem + std::to_string(i);
                    break;
                }
                before += uint64_t(st.st_size);
            }
        }
        if (const auto at = where->in->plainAt(piece->at, piece->size); at && piece->wrap == Wrap::Bundle) { piece->at = *at; piece->wrap = Wrap::None; }
        found.isFixed = found.isFixed || piece->wrap != Wrap::None;
        found.piece = piece->text();
        if (o.kind == 28) textures_.push_back({key, wrap == Wrap::Bundle ? file : "", o.id, look_.found.size()});
        look_.found.push_back(std::move(found));
    }
    return true;
}

uint32_t Unity::placeOf(const std::string& path) {
    const auto [it, isNew] = placed_.try_emplace(path, uint32_t(places_.size()));
    if (isNew) { places_.push_back(path); waiting_ += 2 * (sizeof(std::string) + path.size()); }
    return it->second;
}

bool Unity::add(const std::string& file) {
    const std::string path = folder_ + "/" + file;
    if (file.size() > 7 && !file.compare(file.size() - 7, 7, ".split0")) {
        const auto all = open(path, Wrap::Joined);
        const bool is = all && assets(*all, 0, all->size(), file, lastPart(file), Wrap::Joined);
        hasAny_ = hasAny_ || is;
        return is;
    }
    auto in = open(path, Wrap::None);
    if (!in) return false;
    const auto start = in->some(0, 8);
    if (start.size() < 8) return false;
    if (std::memcmp(start.data(), "Unity", 5)) {
        const bool is = assets(*in, 0, in->size(), file, lastPart(file), Wrap::None);
        hasAny_ = hasAny_ || is;
        return is;
    }
    in = open(path, Wrap::Bundle);
    if (!in) return false;
    hasAny_ = true;
    files_ = in->files();
    Steps steps = Steps::of(in->size());
    for (const auto& one : files_) if (one.at <= in->size() && one.size <= in->size() - one.at && steps.take(one.size)) assets(*in, one.at, one.size, file, one.name, Wrap::Bundle);
    files_.clear();
    return true;
}

Look Unity::finish() {
    std::sort(textures_.begin(), textures_.end(), [](const Texture& a, const Texture& b) { return std::tie(a.file, a.id, a.bundle, a.index) < std::tie(b.file, b.id, b.bundle, b.index); });
    size_t count = 0;
    for (const Sprite& s : sprites_) {
        if (count >= kMostFigures) break;
        const std::string &file = places_[s.file], &bundle = places_[s.bundle];
        // Files in several bundles can have the same name: the one in its own bundle is meant, or the only one there is.
        const auto isIt = [&](auto i) { return i != textures_.end() && i->file == file && i->id == s.id; };
        auto it = std::lower_bound(textures_.begin(), textures_.end(), std::tie(file, s.id, bundle), [](const Texture& a, const auto& b) { return std::tie(a.file, a.id, a.bundle) < b; });
        if (!isIt(it) || it->bundle != bundle) {
            if (!s.isElsewhere) continue;
            it = std::lower_bound(textures_.begin(), textures_.end(), std::tie(file, s.id), [](const Texture& a, const auto& b) { return std::tie(a.file, a.id) < b; });
            if (!isIt(it) || isIt(it + 1)) continue;
        }
        Found& on = look_.found[it->index];
        const int x = int(std::lround(s.x)), w = int(std::lround(s.w)), h = int(std::lround(s.h)), y = on.height - int(std::lround(s.y)) - h;
        if (x + w > on.width || y < 0) continue;
        if (w >= on.width && h >= on.height) continue;   // all of it: the picture itself
        on.figures.push_back({s.name, {x, y, w, h, 0}});
        ++count;
    }
    textures_.clear();
    sprites_ = {};
    places_ = {};
    placed_ = {};
    return std::move(look_);
}

} // namespace Hydrogen::Museum
