// The game museum's engine: what is in which file, and how it is taken out and put in. See Museum.hpp.
#include "runtime/museum/Museum.hpp"
#include "loader/Zip.hpp"
#include "runtime/audio/SoundFile.hpp"
#include "runtime/museum/Pieces.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <numeric>
#include <sys/stat.h>
#include <thread>
#include <zlib.h>

namespace Hydrogen::Museum {
namespace {

using Graphics::Image;
using Graphics::ImagePtr;
using Graphics::Pixels;
using Bytes = std::vector<uint8_t>;

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint32_t le16(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }
Bytes little(uint64_t v, int bytes) { Bytes out; for (int i = 0; i < bytes; ++i) out.push_back(uint8_t(v >> (8 * i))); return out; }

// Not worth a place in the museum: lines and dots that a game stretches, and clicks that hold nothing. Nor what is too long to show.
bool isWorth(const Measured& m) { return m.bytes <= kMostUnpacked && (m.kind == Found::Kind::Sound ? m.seconds >= 0.03 : std::min(m.width, m.height) >= 8); }

Found foundOf(const Measured& m, const std::string& file) {
    Found one;
    one.kind = m.kind;
    one.file = file;
    one.type = m.type;
    one.bytes = m.bytes;
    one.width = m.width; one.height = m.height; one.seconds = m.seconds;
    return one;
}

// ---- Ordinary files that lie somewhere in a file of the game's own kind

void carve(std::span<const uint8_t> d, const std::string& file, Look& look) {
    static const auto starts = [] { std::array<bool, 256> s{}; for (const uint8_t c : {0x89, 0xFF, int('G'), int('R'), int('O'), int('c'), int('F'), int('I'), int('P'), 0xAB, int('D')}) s[c] = true; return s; }();
    const uint8_t* p = d.data();
    Steps steps = Steps::of(d.size());
    for (size_t at = 0; at + 16 <= d.size() && look.found.size() < kMost && !steps.isOver();) {
        if (!starts[p[at]]) { ++at; continue; }
        const uint32_t word = le32(p + at);
        size_t from = at;
        bool isBank = false;
        switch (word) {
            case 0x474E5089: case 0x38464947: case 0x46464952: case 0x5367674F: case 0x66666163: case 0x4D524F46: case 0x03525650: case 0x204D4B50: case 0x58544BAB: case 0x20534444: break;
            case 0x35425346: case 0x34425346: case 0x33425346: isBank = true; break;
            case 0x21525650: if (at < 44) { ++at; continue; } from = at - 44; break;   // a head of the older kind has its mark at its end
            default:
                if (p[at] == 0xFF ? !((word & 0xFFFFFF) == 0xFFD8FF || ((p[at + 1] & 0xE6) == 0xE2 && (p[at + 2] >> 4) % 15 && (p[at + 2] & 12) != 12)) : (word & 0xFFFFFF) != 0x334449) { ++at; continue; }
        }
        if (isBank) {
            if (auto bank = soundBank(d.subspan(at), at, file, Wrap::None, steps)) {
                look.unread += bank->unread;
                for (Found& one : bank->found) if (one.seconds >= 0.03) look.found.push_back(std::move(one));
                at += size_t(std::max<uint64_t>(bank->bytes, 1));
            } else ++at;
            continue;
        }
        const auto m = measure(d.subspan(from), steps);
        if (!m || !m->bytes) { ++at; continue; }
        if (isWorth(*m)) {
            Found one = foundOf(*m, file);
            one.piece = Piece{Wrap::None, Piece::How::File, 0, 0, 0, 0, from, m->bytes}.text();
            look.found.push_back(std::move(one));
        }
        at = std::max(at + 1, from + size_t(m->bytes));
    }
}

// ---- Archives

std::string kindOf(const std::string& name) {
    const size_t dot = name.rfind('.'), slash = name.rfind('/');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return "";
    std::string kind = name.substr(dot + 1);
    for (char& c : kind) c = char(std::tolower(static_cast<unsigned char>(c)));
    return kind;
}

// As much of an entry as there is room for in `out`. `isWhole`: nothing is left.
bool inflated(std::span<const uint8_t> in, Bytes& out, bool* isWhole = nullptr) {
    z_stream z{};
    if (inflateInit2(&z, -15) != Z_OK) return false;
    z.next_in = const_cast<Bytef*>(in.data()); z.avail_in = uInt(in.size());
    z.next_out = out.data(); z.avail_out = uInt(out.size());
    const int status = inflate(&z, Z_SYNC_FLUSH);
    out.resize(out.size() - z.avail_out);
    inflateEnd(&z);
    if (isWhole) *isWhole = status == Z_STREAM_END;
    return status == Z_OK || status == Z_STREAM_END || status == Z_BUF_ERROR;
}

// Where an entry's own bytes start: behind its head, whose name and extra data have lengths of their own.
std::optional<uint64_t> startOf(const Loader::ZipEntry& e, std::span<const uint8_t> d) {
    if (d.size() < 30 || e.localHeaderOffset > d.size() - 30) return std::nullopt;
    const uint8_t* head = &d[size_t(e.localHeaderOffset)];
    const uint64_t at = e.localHeaderOffset + 30 + le16(head + 26) + le16(head + 28);
    if (le32(head) != 0x04034B50 || at > d.size() || e.compressedSize > d.size() - at) return std::nullopt;
    return at;
}
// An archive that was written in one go says an entry's check and sizes behind it, with or without a mark. How long that is
// (0: they stand in the head), or nothing when something else is there.
std::optional<uint64_t> saysBehind(const Loader::ZipEntry& e, std::span<const uint8_t> d, uint64_t start) {
    if (!(e.flags & 8)) return 0;
    const uint64_t at = start + e.compressedSize;
    for (const uint64_t mark : {4u, 0u}) {
        if (12 + mark > d.size() - at) continue;
        const uint8_t* p = &d[size_t(at)];
        if (mark && le32(p) != 0x08074B50) continue;
        if (le32(p + mark) == e.crc32 && le32(p + mark + 4) == e.compressedSize && le32(p + mark + 8) == e.size) return 12 + mark;
    }
    return std::nullopt;
}

// By their place in the list: the entries that can't be changed alone. A change is written where the entry lies, with what it
// says behind it, and to its line in the list. Where one of these is a part of another entry, or an entry reaches into the
// list or what comes with it, the other one is damaged by that. The archive's end, which can stand before its list, is nobody's.
std::vector<bool> shared(const Loader::ZipReader& zip, std::span<const uint8_t> d) {
    struct Room { uint64_t from, to; size_t entry; };
    const auto& entries = zip.entries();
    std::vector<Room> rooms{{zip.endsAt(), zip.endsUntil(), entries.size()}};
    std::vector<bool> are(entries.size() + 1);
    uint64_t list = zip.endsAt();
    for (const auto& e : entries) list = std::min(list, e.listedAt);
    for (size_t i = 0; i < entries.size(); ++i) {
        if (d.size() < 46 || entries[i].listedAt > d.size() - 46) { are[i] = true; continue; }   // the file has got shorter since it was read
        const uint8_t* line = &d[size_t(entries[i].listedAt)];
        rooms.push_back({entries[i].listedAt, entries[i].listedAt + 46 + le16(line + 28) + le16(line + 30) + le16(line + 32), i});
        const auto at = startOf(entries[i], d);
        if (!at) continue;
        rooms.push_back({entries[i].localHeaderOffset, *at + entries[i].compressedSize + saysBehind(entries[i], d, *at).value_or(0), i});
        are[i] = rooms.back().to > list || entries[i].isLong;   // its sizes stand somewhere else
    }
    std::sort(rooms.begin(), rooms.end(), [](const Room& a, const Room& b) { return a.from < b.from; });
    size_t last = 0;   // of those so far, the one that reaches the furthest
    for (size_t i = 1; i < rooms.size(); ++i) {
        if (rooms[i].from < rooms[last].to) are[rooms[i].entry] = are[rooms[last].entry] = true;
        if (rooms[i].to > rooms[last].to) last = i;
    }
    return are;
}

// The list of what is in an archive of a game's is much shorter than this. One that says more isn't taken into memory.
constexpr uint64_t kMostListed = 16u << 20;

bool archive(const std::string& path, std::span<const uint8_t> d, const std::string& file, Look& look) {
    try {
        const Loader::ZipReader zip(path, kMostListed);
        Steps steps(uint64_t(d.size()) * 16 + (64u << 20));   // bytes to unpack, and to: a few entries can say they are very much, or all be the same one
        const std::vector<bool> isShared = shared(zip, d);
        for (size_t i = 0; i < zip.entries().size(); ++i) {
            const auto& e = zip.entries()[i];
            if (look.found.size() >= kMost) break;
            if (e.isDirectory() || e.isSymlink() || !e.size || e.size > 64u << 20 || (e.method != 0 && e.method != 8) || (e.method == 0 && e.compressedSize != e.size)) continue;
            const auto at = startOf(e, d);
            if (!at) continue;
            const auto packed = d.subspan(size_t(*at), size_t(e.compressedSize));
            const std::string kind = kindOf(e.name);
            const bool isList = e.size < 4u << 20 && (kind == "plist" || kind == "json" || kind == "xml" || kind == "atlas" || kind == "txt" || kind == "dat");
            Bytes start(size_t(std::min<uint64_t>(e.size, 32)));
            if (e.method && !steps.take(e.compressedSize)) break;   // all of it can go into its first bytes
            if (e.method) { if (!inflated(packed, start)) continue; } else start.assign(packed.begin(), packed.begin() + std::ptrdiff_t(start.size()));
            Found one;
            // Its first bytes say whether the rest is worth unpacking.
            if (start.size() >= 16 && start[0] && (std::strchr("\x89\xFFGROcFIP\xAB""D4", start[0]) || !std::memcmp(&start[4], "ftyp", 4))) {
                if (!steps.take(e.size + (e.method ? e.compressedSize : 0))) break;
                Bytes all(size_t(e.size));
                if (e.method) { if (!inflated(packed, all) || all.size() != e.size) continue; } else all.assign(packed.begin(), packed.end());
                const auto m = measure(all);
                if (m && !isWorth(*m)) continue;
                if (m) { one = foundOf(*m, file); one.bytes = e.size; }
            }
            if (one.file.empty()) {
                if (!isList) continue;
                one.kind = Found::Kind::List;
                one.file = file;
                one.type = kind;
                one.bytes = e.size;
            }
            one.name = e.name;
            one.piece = Piece{Wrap::None, Piece::How::Entry, e.method, int(e.size), 0, 0, *at, e.compressedSize ? e.compressedSize : 1}.text();
            one.isFixed = isShared[i] || !saysBehind(e, d, *at);
            look.found.push_back(std::move(one));
        }
        return true;
    } catch (const Loader::ZipError&) { return false; }
}

// Quake / Half-Life / Xash3D PACK archive: 12-byte header + 64-byte directory entries, all stored uncompressed.
bool quakePak(std::span<const uint8_t> d, const std::string& file, Look& look) {
    if (d.size() < 12 || le32(d.data()) != 0x4B434150) return false;
    const uint64_t dirOff = le32(d.data() + 4), dirSize = le32(d.data() + 8);
    if (dirOff > d.size() || dirSize > d.size() - dirOff || dirSize % 64 != 0) return false;
    const size_t count = size_t(dirSize / 64);
    Steps steps = Steps::of(d.size());
    for (size_t i = 0; i < count && look.found.size() < kMost && !steps.isOver(); ++i) {
        const uint8_t* ent = d.data() + size_t(dirOff) + i * 64;
        const uint64_t off = le32(ent + 56), sz = le32(ent + 60);
        if (!sz || off > d.size() || sz > d.size() - off || sz > kMostUnpacked) continue;
        size_t nlen = 0;
        while (nlen < 56 && ent[nlen]) ++nlen;
        const std::string name(reinterpret_cast<const char*>(ent), nlen);
        const auto m = measure(d.subspan(size_t(off), size_t(sz)), steps);
        if (!m || !isWorth(*m)) continue;
        Found one = foundOf(*m, file);
        one.bytes = sz;
        one.name = name;
        one.piece = Piece{Wrap::None, Piece::How::File, 0, 0, 0, 0, off, sz}.text();
        look.found.push_back(std::move(one));
    }
    return true;
}

// Programs, films and fonts: nothing in them is for the museum, and nobody changes them there.
bool isOther(std::span<const uint8_t> d) {
    const uint32_t word = le32(d.data());
    if (word == 0xFEEDFACE || word == 0xFEEDFACF || word == 0xBEBAFECA || word == 0x464C457F || word == 0x0A786564 || (word & 0xFFFF) == 0x5A4D || word == 0x00000100 || word == 0x4F54544F) return true;
    return !std::memcmp(d.data() + 4, "ftyp", 4) && std::memcmp(d.data() + 8, "M4A ", 4);
}

// `hasRoom`: for figures. Without it they aren't put together at all.
void lookInto(const std::string& path, const std::string& file, bool hasRoom, Look& look) {
    const auto in = open(path, Wrap::None);
    if (!in || in->size() < 32) return;
    const auto d = in->all();
    if (isOther(d)) return;
    if (le32(d.data()) == 0x04034B50 && archive(path, d, file, look)) return;
    if (le32(d.data()) == 0x4B434150 && quakePak(d, file, look)) return;
    if (kindOf(file) == "sc") {
        supercell(path, file, hasRoom, look);
        return;
    }
    // An ordinary file with another name.
    if (const auto m = measure(d); m && m->bytes * 20 >= d.size() * 19) {
        if (isWorth(*m)) look.found.push_back(foundOf(*m, file));
        return;
    }
    const size_t had = look.found.size();
    carve(d, file, look);
    // An archive that can't be read says what is in it somewhere, with checks. A change would make that untrue.
    if (le32(d.data()) == 0x04034B50) for (size_t i = had; i < look.found.size(); ++i) look.found[i].isFixed = true;
}

// What was unpacked last stays open: a bundle is packed as a whole, and holds many pictures that are shown together.
struct Kept {
    std::mutex mu;
    std::string of;   // its path, and what tells it from another one there
    std::unique_ptr<Contents> contents;
};
Kept& kept() { static Kept one; return one; }

bool readFrom(const std::string& path, const Piece& piece, Bytes& out) {
    if (piece.wrap != Wrap::Bundle && piece.wrap != Wrap::Supercell) {
        const auto in = open(path, piece.wrap);
        return in && in->read(piece.at, size_t(piece.size), out);
    }
    struct stat st{};
    if (::stat(path.c_str(), &st)) return false;
    const std::string of = std::string(1, char(piece.wrap)) + std::to_string(st.st_ino) + "." + std::to_string(st.st_size) + "." + std::to_string(st.st_mtime) + path;
    Kept& last = kept();
    const std::lock_guard lock(last.mu);
    if (last.of != of) {
        last.contents = nullptr;   // the old one's memory first
        last.of.clear();
        last.contents = open(path, piece.wrap);
        if (!last.contents) return false;
        last.of = of;
    }
    return last.contents->read(piece.at, size_t(piece.size), out);
}

std::optional<Bytes> bytesOf(const std::string& path, const Piece& piece, size_t most = SIZE_MAX) {
    const bool isPacked = piece.how == Piece::How::Entry && piece.a == 8;
    Bytes out;
    if (piece.size > kMostUnpacked || (!isPacked && piece.size > most) || !readFrom(path, piece, out)) return std::nullopt;
    if (isPacked) {
        // Another one may lie there by now, of another size: as much as it unpacks to.
        for (size_t room = std::min(most, size_t(std::min(piece.b, 64 << 20))) + 64; room <= 128u << 20; room *= 2) {
            Bytes all(room);
            bool isWhole = false;
            if (!inflated(out, all, &isWhole) || all.size() > most) return std::nullopt;
            if (isWhole) return all;
            if (all.size() < room) break;   // it ends too soon
        }
        return std::nullopt;
    }
    return out;
}

void turnOver(Image& p) {
    const auto row = std::ptrdiff_t(p.width) * 4;
    for (int y = 0; y < p.height / 2; ++y) std::swap_ranges(p.rgba.begin() + y * row, p.rgba.begin() + (y + 1) * row, p.rgba.begin() + (p.height - 1 - y) * row);
}
// Stored in squares of 32 pixels, one after the other.
void unsquared(Image& p) {
    const Bytes from = p.rgba;
    size_t at = 0;
    for (int by = 0; by < p.height; by += 32) for (int bx = 0; bx < p.width; bx += 32)
        for (int y = by; y < std::min(by + 32, p.height); ++y) for (int x = bx; x < std::min(bx + 32, p.width); ++x, at += 4) std::memcpy(&p.rgba[size_t(y * p.width + x) * 4], &from[at], 4);
}

// ---- Putting something in

Bytes deflated(const Bytes& in) {
    z_stream z{};
    if (deflateInit2(&z, 9, Z_DEFLATED, -15, 9, Z_DEFAULT_STRATEGY) != Z_OK) return {};
    Bytes out(deflateBound(&z, uLong(in.size())) + 16);
    z.next_in = const_cast<Bytef*>(in.data()); z.avail_in = uInt(in.size());
    z.next_out = out.data(); z.avail_out = uInt(out.size());
    const int status = deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return status == Z_STREAM_END ? out : Bytes{};
}

// An entry's check and its two sizes stand twice in an archive: in the list at its end, and before the entry (`head`, 0: not
// there) or behind it (`behind` bytes long).
struct Says { uint64_t list = 0, head = 0, behind = 0; };
std::optional<Says> entrySays(const std::string& path, const Piece& piece) {
    const auto in = open(path, Wrap::None);
    if (!in) return std::nullopt;
    const auto d = in->all();
    try {
        const Loader::ZipReader zip(path, kMostListed);
        for (size_t i = 0; i < zip.entries().size(); ++i) {
            const auto& e = zip.entries()[i];
            if (startOf(e, d) != piece.at || e.listedAt < piece.at) continue;
            if (shared(zip, d)[i]) return std::nullopt;
            const auto behind = saysBehind(e, d, piece.at);
            const uint64_t room = e.listedAt - piece.at;
            if (!behind || piece.size > room || *behind > room - piece.size) return std::nullopt;
            const uint8_t* head = &d[size_t(e.localHeaderOffset) + 14];
            const bool isEmpty = *behind && std::all_of(head, head + 12, [](uint8_t b) { return b == 0; });
            return Says{e.listedAt + 16, isEmpty ? 0 : e.localHeaderOffset + 14, *behind};
        }
    } catch (const Loader::ZipError&) {}
    return std::nullopt;
}

bool isArchive(const std::string& path) {
    const auto in = open(path, Wrap::None);
    return in && in->size() >= 4 && le32(in->all().data()) == 0x04034B50;
}

// `made` in the place of a piece that is a file, or nothing when there is no room for it.
std::vector<Patch> written(const std::string& path, const Piece& piece, Bytes made) {
    if (made.empty()) return {};
    if (piece.how == Piece::How::File) {
        if (made.size() > piece.size || isArchive(path)) return {};
        made.resize(size_t(piece.size));   // what follows the end of such a file is not looked at
        return {{piece.at, std::move(made)}};
    }
    if (piece.how != Piece::How::Entry || made.size() > 0x7FFFFFFF) return {};
    const uint32_t check = uint32_t(::crc32(0, made.data(), uInt(made.size()))), size = uint32_t(made.size());
    Bytes packed = piece.a == 8 ? deflated(made) : std::move(made);
    if (packed.empty() || packed.size() > piece.size) return {};
    const uint32_t bytes = uint32_t(packed.size());
    const auto says = entrySays(path, piece);
    if (!says) return {};
    Bytes said = little(check, 4);
    for (const uint32_t v : {bytes, size}) for (const uint8_t b : little(v, 4)) said.push_back(b);
    if (says->behind > 12) for (const uint8_t b : little(0x08074B50, 4)) packed.push_back(b);
    if (says->behind) packed.insert(packed.end(), said.begin(), said.end());
    packed.resize(size_t(piece.size + says->behind));   // nothing of the old one stays behind it
    std::vector<Patch> patches{{piece.at, std::move(packed)}, {says->list, said}};
    if (says->head) patches.push_back({says->head, said});
    return patches;
}

// The first things in the files' order, and the first figures on them. How many are left.
size_t cut(std::vector<Look>& parts) {
    size_t finds = 0, figures = 0;
    for (Look& part : parts) {
        if (part.found.size() > kMost - finds) { part.found.resize(kMost - finds); part.found.shrink_to_fit(); }
        finds += part.found.size();
        for (Found& one : part.found) {
            if (one.figures.size() > kMostFigures - figures) { one.figures.resize(kMostFigures - figures); one.figures.shrink_to_fit(); }
            figures += one.figures.size();
        }
    }
    return finds + figures;
}

// Fewer shades of each colour: hardly seen at first, and such a picture packs smaller.
Image coarser(const Image& from, int bits) {
    Image p = from;
    const int most = (1 << bits) - 1;
    for (size_t i = 0; i < p.rgba.size(); i += 4) for (size_t c = 0; c < 4; ++c) p.rgba[i + c] = uint8_t(((p.rgba[i + c] * most + 127) / 255) * 255 / most);
    for (size_t i = 0; i < p.rgba.size(); i += 4) for (size_t c = 0; c < 3; ++c) p.rgba[i + c] = std::min(p.rgba[i + c], p.rgba[i + 3]);
    return p;
}

} // namespace

void forget() {
    const std::lock_guard lock(kept().mu);
    kept().contents = nullptr;
    kept().of.clear();
}

std::vector<Patch> asItIs(const std::string& path, const std::string& text) {
    const auto piece = Piece::read(text);
    if (!piece || piece->wrap != Wrap::None || piece->size > kMostUnpacked || (piece->how == Piece::How::File && isArchive(path))) return {};
    std::vector<Patch> patches{{piece->at, Bytes(size_t(piece->size))}};
    if (piece->how == Piece::How::Entry) {
        const auto says = entrySays(path, *piece);
        if (!says) return {};
        patches[0].bytes.resize(size_t(piece->size + says->behind));
        patches.push_back({says->list, Bytes(12)});
        if (says->head) patches.push_back({says->head, Bytes(12)});
    }
    const auto in = open(path, Wrap::None);
    for (Patch& p : patches) if (!in || !in->read(p.at, p.bytes.size(), p.bytes)) return {};
    return patches;
}

Look look(const std::string& folder, const std::vector<std::string>& files) {
    // Unity's first: they say what lies in the files beside them.
    Unity unity(folder);
    std::vector<std::string> rest;
    for (const std::string& file : files) {
        const std::string kind = kindOf(file);
        if (kind.size() > 5 && !kind.compare(0, 5, "split") && kind != "split0") continue;
        if (!unity.add(file)) rest.push_back(file);
    }
    // That is the first part, and each other file is one.
    std::vector<Look> parts(1);
    parts[0] = unity.finish();
    if (unity.hasAny()) std::erase_if(rest, [](const std::string& f) { const std::string k = kindOf(f); return k == "ress" || k == "resg" || k == "resource" || k == "res"; });
    // The others side by side: each is read from its start to its end.
    parts.resize(rest.size() + 1);
    std::atomic<size_t> next{0}, finds{parts[0].found.size()};
    std::mutex mutex;
    size_t held = 0, done = 1, figures = 0;   // of the first `done` parts, with nothing missing between them
    std::vector<bool> isDone(parts.size());
    const auto figuresOn = [](const Look& part) { return std::accumulate(part.found.begin(), part.found.end(), size_t(0), [](size_t n, const Found& one) { return n + one.figures.size(); }); };
    figures = figuresOn(parts[0]);
    std::atomic<bool> hasRoom{figures < kMostFigures};
    const auto work = [&] {
        // They are begun in order: when those that are done have enough, no later one can add to it.
        while (finds < kMost) {
            const size_t i = next++;
            if (i >= rest.size()) return;
            Look part;
            try { lookInto(folder + "/" + rest[i], rest[i], hasRoom, part); } catch (const std::bad_alloc&) { part = {}; }
            const std::lock_guard lock(mutex);
            finds += part.found.size();
            for (const Found& one : part.found) held += 1 + one.figures.size();
            parts[i + 1] = std::move(part);
            isDone[i + 1] = true;
            // Only when everything before a file has filled the museum with figures, it has none to give. So it is the same however long each file takes.
            for (; hasRoom && done < parts.size() && isDone[done]; ++done) if ((figures += figuresOn(parts[done])) >= kMostFigures) hasRoom = false;
            // Not all the figures of many files are kept until the end. What goes comes after enough others already.
            if (held > 2 * (kMost + kMostFigures)) held = cut(parts);
        }
    };
    std::vector<std::thread> threads;
    for (int i = 0; i < 3 && size_t(i) + 1 < rest.size(); ++i) threads.emplace_back(work);
    work();
    for (std::thread& t : threads) t.join();
    cut(parts);
    Look all;
    for (Look& part : parts) {
        all.unread += part.unread;
        std::move(part.found.begin(), part.found.end(), std::back_inserter(all.found));
    }
    return all;
}

ImagePtr picture(const std::string& path, const std::string& text) {
    const auto piece = Piece::read(text);
    if (!piece || piece->how == Piece::How::Samples) return nullptr;
    const auto data = bytesOf(path, *piece);
    if (!data) return nullptr;
    if (piece->how != Piece::How::Pixels) return Graphics::decodeArt(data->data(), data->size());
    const auto plain = Graphics::decodeBare(piece->bare(), data->data(), data->size());
    if (!plain || !(piece->d & (2 | 8))) return plain;
    auto image = std::make_shared<Image>(*plain);
    if (piece->d & 8) unsquared(*image);
    if (piece->d & 2) turnOver(*image);
    return image;
}

std::vector<uint8_t> file(const std::string& path, const std::string& text, size_t most) {
    const auto piece = Piece::read(text);
    if (!piece || piece->how == Piece::How::Pixels || piece->size > kMostUnpacked) return {};
    if (piece->how != Piece::How::Samples) return bytesOf(path, *piece, most).value_or(Bytes{});
    // The sound's file is longer than its samples here, or shorter.
    const bool isMp3 = piece->a == int(Samples::PaddedMp3);
    const int channels = std::clamp(piece->c, 1, 2);
    const size_t frames = piece->a == int(Samples::Pcm16) ? size_t(piece->size) / 2 / size_t(channels)
                        : piece->a == int(Samples::Pcm8) ? size_t(piece->size) / size_t(channels) : size_t(piece->size) / 36 / size_t(channels) * 64;
    if (!isMp3 && Runtime::Audio::waveFileSize(frames, piece->b, piece->b, channels) > most) return {};
    const auto data = bytesOf(path, *piece);
    if (!data) return {};
    if (isMp3) { double seconds = 0; auto song = mp3Without(*data, seconds); return song.size() <= most ? song : Bytes{}; }
    Runtime::Audio::DecodedAudio sound;
    sound.sampleRate = piece->b;
    sound.channels = channels;
    std::vector<int16_t>& pcm = sound.stereoPcm;
    if (piece->a == int(Samples::Pcm16) || piece->a == int(Samples::Pcm8)) {
        const size_t each = piece->a == int(Samples::Pcm16) ? 2 : 1;
        pcm.reserve(frames * 2);
        for (size_t i = 0; i < frames; ++i) for (int c = 0; c < 2; ++c) {
            const size_t at = (i * size_t(channels) + size_t(std::min(c, channels - 1))) * each;
            pcm.push_back(each == 2 ? int16_t(le16(&(*data)[at])) : int16_t(int8_t((*data)[at]) * 256));
        }
    } else {
        // Blocks of 36 bytes for each channel: where it starts, then 64 steps of four bits. Two channels take turns by the block.
        static constexpr int kMove[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
        static constexpr int kSteps[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337,
            371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493,
            10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
        const size_t blocks = frames / 64;
        pcm.assign(blocks * 64 * 2, 0);
        for (size_t b = 0; b < blocks; ++b) for (int c = 0; c < channels; ++c) {
            const uint8_t* p = &(*data)[b * 36 * size_t(channels)];   // the heads of both, then four bytes of each in turn
            const uint8_t* head = p + 4 * c;
            int value = int16_t(le16(head)), index = std::clamp(int(head[2]), 0, 88);
            for (int i = 0; i < 64; ++i) {
                const uint8_t byte = p[4 * channels + (i / 8 * channels + c) * 4 + i % 8 / 2];
                const int nibble = i & 1 ? byte >> 4 : byte & 15, step = kSteps[index];
                const int by = (step >> 3) + (nibble & 1 ? step >> 2 : 0) + (nibble & 2 ? step >> 1 : 0) + (nibble & 4 ? step : 0);
                value = std::clamp(value + (nibble & 8 ? -by : by), -32768, 32767);
                index = std::clamp(index + kMove[nibble & 7], 0, 88);
                const size_t at = (b * 64 + size_t(i)) * 2;
                pcm[at + size_t(c)] = int16_t(value);
                if (channels == 1) pcm[at + 1] = int16_t(value);
            }
        }
    }
    return Runtime::Audio::waveFile(sound, piece->b, channels);
}

std::vector<Patch> put(const std::string& path, const std::string& text, const Image& picture) {
    const auto piece = Piece::read(text);
    if (!piece || piece->wrap != Wrap::None || piece->how == Piece::How::Samples) return {};
    const auto old = bytesOf(path, *piece);
    if (!old) return {};
    if (piece->how == Piece::How::Pixels) {
        if (piece->d & 8) return {};
        Image upright = picture;
        if (piece->d & 2) turnOver(upright);
        Bytes made = Graphics::encodeBare(piece->bare(), old->data(), old->size(), upright);
        if (made.empty()) return {};
        return {{piece->at, std::move(made)}};
    }
    for (int bits = 8; bits >= 3; --bits) {
        const Bytes made = Graphics::encodeLike(old->data(), old->size(), bits == 8 ? picture : coarser(picture, bits));
        if (made.empty()) return {};
        if (auto patches = written(path, *piece, made); !patches.empty()) return patches;
    }
    return {};
}

std::vector<Patch> put(const std::string& path, const std::string& text, std::span<const uint8_t> sound) {
    using namespace Runtime::Audio;
    const auto piece = Piece::read(text);
    if (!piece || piece->wrap != Wrap::None || piece->how == Piece::How::Pixels || sound.size() < 16) return {};
    const Bytes old = file(path, text);
    const auto was = measure(old), is = measure(sound);
    if (!was || was->kind != Found::Kind::Sound) return {};
    if (std::strcmp(was->type, "wav")) {
        // Packed: only one of the same kind can take its place, and only a shorter one.
        if (piece->how == Piece::How::Samples || !is || std::strcmp(is->type, was->type)) return {};
        return written(path, *piece, Bytes(sound.begin(), sound.end()));
    }
    if (piece->how == Piece::How::Samples && piece->a != int(Samples::Pcm16)) return {};
    const DecodedAudio before = decode(old.data(), old.size());
    DecodedAudio made = decode(sound.data(), sound.size());
    if (made.stereoPcm.empty() || before.sampleRate <= 0 || made.sampleRate <= 0) return {};
    // It gets as many bytes as there were. Plain sounds have room for just as long a one; what was packed (as ADPCM) has
    // less, so there the new one gets fewer samples a second before anything is cut off.
    const bool isBare = piece->how == Piece::How::Samples;
    const size_t room = (piece->how == Piece::How::Entry ? old.size() : size_t(piece->size)) - (isBare ? 0 : 44), channels = size_t(std::clamp(before.channels, 1, 2)), frames = room / 2 / channels;
    if (!frames || old.size() < 44) return {};
    int rate = before.sampleRate;
    const double lasts = double(made.stereoPcm.size() / 2) / made.sampleRate;
    if (!isBare && double(before.stereoPcm.size() / 2) > double(frames) * 1.1) rate = std::clamp(int(double(frames) / std::max(lasts, 0.05)), std::min(8000, rate), rate);
    Bytes wave = waveFile(made, rate, int(channels));
    if (wave.size() < 44) return {};
    const size_t had = (wave.size() - 44) / 2 / channels;
    wave.resize(44 + frames * 2 * channels);
    if (had > frames) {
        // It ends sooner: softly.
        const size_t soft = std::min<size_t>(frames, size_t(rate) / 50);
        for (size_t i = 0; i < soft * channels; ++i) {
            uint8_t* p = &wave[wave.size() - 2 - i * 2];
            const int v = int16_t(le16(p)) * int(i / channels) / int(soft);
            p[0] = uint8_t(v); p[1] = uint8_t(v >> 8);
        }
    }
    if (isBare) return {{piece->at, Bytes(wave.begin() + 44, wave.end())}};
    const Bytes data = little(wave.size() - 44, 4), whole = little(wave.size() - 8, 4);
    std::copy(data.begin(), data.end(), wave.begin() + 40);
    std::copy(whole.begin(), whole.end(), wave.begin() + 4);
    // In an archive it has to pack as small as the old one. Fewer steps between loud and quiet do that.
    for (int bits = 0; bits <= 10; bits += 2) {
        Bytes one = wave;
        for (size_t i = 44; bits && i + 1 < one.size(); i += 2) {
            const int v = std::min(((int(int16_t(le16(&one[i]))) + (1 << bits >> 1)) >> bits) * (1 << bits), 32767);
            one[i] = uint8_t(v); one[i + 1] = uint8_t(v >> 8);
        }
        if (auto patches = written(path, *piece, std::move(one)); !patches.empty()) return patches;
        if (piece->how != Piece::How::Entry || piece->a != 8) break;
    }
    return {};
}

} // namespace Hydrogen::Museum
