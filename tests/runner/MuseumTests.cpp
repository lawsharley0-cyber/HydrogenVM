// What the game museum finds inside a game's larger files (runtime/museum/Museum.hpp), how it is taken out, and how something
// else is put in its place. The files are made here from the formats' descriptions, not with the code under test.
#include "loader/Zip.hpp"
#include "runtime/audio/SoundFile.hpp"
#include "runtime/museum/Museum.hpp"
#include "runtime/museum/Unpack.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <unistd.h>
#include <zlib.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

using namespace Hydrogen;
using Museum::Found;
namespace fs = std::filesystem;

namespace {

using Bytes = std::vector<uint8_t>;

void put(Bytes& out, uint64_t v, int bytes = 4, bool big = false) { for (int i = 0; i < bytes; ++i) out.push_back(uint8_t(v >> (8 * (big ? bytes - 1 - i : i)))); }
void add(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }
void text(Bytes& out, const std::string& s, bool ends = false) { out.insert(out.end(), s.begin(), s.end()); if (ends) out.push_back(0); }
void fill(Bytes& out, size_t to) { while (out.size() % to) out.push_back(0); }
void real(Bytes& out, float v, bool big = false) { uint32_t u; std::memcpy(&u, &v, 4); put(out, u, 4, big); }

Graphics::Image painted(int w, int h, int seed) {   // stripes and a slope: every place looks different
    Graphics::Image p;
    p.width = w; p.height = h; p.opaque = true;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) for (const int v : {x * 255 / w, y * 255 / h, (x / 4 + seed) % 2 * 255, 255}) p.rgba.push_back(uint8_t(v));
    return p;
}
// Pixels with four bits a colour, the last row first, as Unity has them: the small end first in every file.
Bytes packed4444(const Graphics::Image& p) {
    Bytes out;
    for (int y = p.height - 1; y >= 0; --y) for (int x = 0; x < p.width; ++x) {
        const uint8_t* c = &p.rgba[size_t(y * p.width + x) * 4];
        put(out, uint32_t(c[0] >> 4 << 12 | c[1] >> 4 << 8 | c[2] >> 4 << 4 | c[3] >> 4), 2);
    }
    return out;
}
bool alike(const Graphics::ImagePtr& a, const Graphics::Image& b, int by = 17) {
    if (!a || a->width != b.width || a->height != b.height) return false;
    for (size_t i = 0; i < b.rgba.size(); ++i) if (std::abs(int(a->rgba[i]) - int(b.rgba[i])) > by) return false;
    return true;
}
Bytes wave(double seconds, int rate, int height, int channels = 1) {
    const uint32_t bytes = uint32_t(seconds * rate) * 2 * uint32_t(channels);
    Bytes out;
    text(out, "RIFF"); put(out, 36 + bytes); text(out, "WAVEfmt "); put(out, 16); put(out, 1, 2); put(out, uint32_t(channels), 2);
    put(out, uint32_t(rate)); put(out, uint32_t(rate * 2 * channels)); put(out, uint32_t(2 * channels), 2); put(out, 16, 2); text(out, "data"); put(out, bytes);
    for (uint32_t i = 0; i < bytes / 2; ++i) put(out, uint16_t(int16_t((i / 20 % 2 ? 1 : -1) * height)), 2);
    return out;
}
Bytes mp3(int frames, size_t padded = 0) {   // 128 kbit/s, 44,100 a second, silence: 417 bytes a frame
    Bytes out;
    for (int i = 0; i < frames; ++i) { Bytes one{0xFF, 0xFB, 0x90, 0xC0}; one.resize(417); add(out, one); if (padded) fill(out, padded); }
    return out;
}
int loudest(const Bytes& sound) {
    const auto pcm = Runtime::Audio::decode(sound.data(), sound.size());
    int most = 0;
    for (const int16_t v : pcm.stereoPcm) most = std::max(most, std::abs(int(v)));
    return most;
}

// ---- Unity

struct Object { int kind; int id; Bytes data; };
struct Unity {
    int format; std::string version; bool big = false;
    std::vector<Object> objects;
    std::vector<std::string> others = {};                               // files that its objects point into
    void number(Bytes& out, uint64_t v, int bytes = 4) const { put(out, v, bytes, big); }
    void counted(Bytes& out, const std::string& s) const { number(out, s.size()); text(out, s); fill(out, 4); }
    void data(Bytes& out, const Bytes& d) const { number(out, d.size()); add(out, d); fill(out, 4); }
    // The list of objects first, then the objects. Formats 9 (Unity 4) and 17 (Unity 5.5 to 2018).
    Bytes file() const {
        Bytes list, all;
        text(list, version, true);
        number(list, 9);                                                // which phone
        if (format >= 13) list.push_back(0);                            // no descriptions of the kinds
        std::vector<int> kinds;
        for (const Object& o : objects) if (std::find(kinds.begin(), kinds.end(), o.kind) == kinds.end()) kinds.push_back(o.kind);
        if (format < 13) number(list, 0);
        else { number(list, kinds.size()); for (const int k : kinds) { number(list, uint32_t(k)); put(list, 0, 3); list.resize(list.size() + (k == 114 ? 32 : 16), 7); } }
        if (format < 14) number(list, 0);                               // short numbers for the objects
        number(list, objects.size());
        for (const Object& o : objects) {
            fill(all, 8);
            if (format >= 14) while ((20 + list.size()) % 4) list.push_back(0);
            number(list, uint64_t(o.id), format >= 14 ? 8 : 4);
            number(list, all.size()); number(list, o.data.size());
            if (format < 16) { number(list, uint32_t(o.kind)); number(list, uint32_t(o.kind), 2); number(list, 0, 2); }
            else number(list, uint64_t(std::find(kinds.begin(), kinds.end(), o.kind) - kinds.begin()));
            add(all, o.data);
        }
        if (format >= 11) number(list, 0);
        number(list, others.size());
        for (const std::string& other : others) { list.push_back(0); list.resize(list.size() + 20); text(list, other, true); }
        list.push_back(0);
        Bytes out;
        const size_t from = (20 + list.size() + 15) / 16 * 16;
        for (const size_t v : {list.size(), from + all.size(), size_t(format), from}) put(out, v, 4, true);
        put(out, big, 1); put(out, 0, 3);
        add(out, list);
        fill(out, 16);
        add(out, all);
        return out;
    }
};
Bytes texture4(const Unity& u, const std::string& name, const Graphics::Image& p) {   // Unity 4: format 13 is RGBA4444
    Bytes out;
    u.counted(out, name);
    const Bytes data = packed4444(p);
    for (const int v : {p.width, p.height, int(data.size()), 13}) u.number(out, uint32_t(v));
    out.resize(out.size() + 8); u.number(out, 1); u.number(out, 2);
    for (int i = 0; i < 6; ++i) u.number(out, 0);                       // how it is drawn
    u.data(out, data);
    return out;
}
Bytes sprite4(const Unity& u, const std::string& name, int on, float x, float y, float w, float h, int in = 0) {
    Bytes out;
    u.counted(out, name);
    for (const float v : {0.f, 0.f, w, h, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 100.f}) real(out, v, u.big);
    u.number(out, 1);
    u.number(out, uint32_t(in)); u.number(out, uint32_t(on));
    u.number(out, 1); out.resize(out.size() + 12);                      // corners
    u.number(out, 3); out.resize(out.size() + 6); fill(out, 4);
    for (const float v : {x, y, w, h}) real(out, v, u.big);
    out.resize(out.size() + 24);
    return out;
}
Bytes fsb5(const Bytes& sound, int rateCode, uint32_t mode = 2) {
    const Bytes pcm(sound.begin() + 44, sound.end());
    const uint64_t head = uint64_t(rateCode) << 1 | uint64_t(pcm.size() / 2) << 34;
    Bytes out;
    text(out, "FSB5");
    for (const uint64_t v : {uint64_t(1), uint64_t(1), uint64_t(8), uint64_t(0), uint64_t((pcm.size() + 31) / 32 * 32), uint64_t(mode)}) put(out, v);
    out.resize(60);
    put(out, head, 8);
    add(out, pcm);
    while ((out.size() - 68) % 32) out.push_back(0);
    return out;
}
Bytes fsb34(char version, const std::vector<std::pair<std::string, Bytes>>& sounds) {
    Bytes heads, data;
    for (const auto& [name, sound] : sounds) {
        const uint32_t bytes = uint32_t(sound.size() - 44);
        const size_t at = heads.size();
        put(heads, 80, 2); text(heads, name); heads.resize(at + 32);
        for (const uint32_t v : {bytes / 2, bytes, 0u, 0u, 0x30u, 22050u}) put(heads, v);
        put(heads, 255, 2); put(heads, 128, 2); put(heads, 128, 2); put(heads, 1, 2);
        heads.resize(at + 80);
        data.insert(data.end(), sound.begin() + 44, sound.end());
    }
    Bytes out;
    text(out, std::string("FSB") + version);
    for (const size_t v : {sounds.size(), heads.size(), data.size(), size_t(0x30001), size_t(0)}) put(out, v);
    out.resize(version == '4' ? 48 : 24);
    add(out, heads); add(out, data);
    return out;
}

// ---- An archive: names, contents, packed or not.
Bytes zip(const std::vector<std::tuple<std::string, Bytes, bool>>& files) {
    Bytes out, list;
    for (const auto& [name, data, isPacked] : files) {
        Bytes in = data;
        if (isPacked) {
            z_stream z{};
            deflateInit2(&z, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
            in.resize(deflateBound(&z, uLong(data.size())));
            z.next_in = const_cast<Bytef*>(data.data()); z.avail_in = uInt(data.size()); z.next_out = in.data(); z.avail_out = uInt(in.size());
            deflate(&z, Z_FINISH);
            in.resize(z.total_out);
            deflateEnd(&z);
        }
        const size_t at = out.size();
        Bytes same;
        put(same, 20, 2); put(same, 0, 2); put(same, isPacked ? 8 : 0, 2); put(same, 0); put(same, ::crc32(0, data.data(), uInt(data.size()))); put(same, in.size()); put(same, data.size()); put(same, name.size(), 2); put(same, 0, 2);
        put(out, 0x04034B50); add(out, same); text(out, name); add(out, in);
        put(list, 0x02014B50); put(list, 20, 2); add(list, same); put(list, 0, 2); put(list, 0, 2); put(list, 0, 2); put(list, 0); put(list, at); text(list, name);
    }
    const size_t at = out.size();
    add(out, list);
    put(out, 0x06054B50); put(out, 0); put(out, files.size(), 2); put(out, files.size(), 2); put(out, list.size()); put(out, at); put(out, 0, 2);
    return out;
}

// ---- A bundle of Unity's newer kind. Blocks "packed" as LZ4 that holds no repeats, which is how that starts out.
Bytes lz4(const Bytes& d) {
    Bytes out;
    out.push_back(uint8_t(std::min<size_t>(d.size(), 15) << 4));
    if (d.size() >= 15) { size_t left = d.size() - 15; for (; left >= 255; left -= 255) out.push_back(255); out.push_back(uint8_t(left)); }
    add(out, d);
    return out;
}
Bytes bundle(const std::vector<std::pair<std::string, Bytes>>& files, bool isPacked) {
    Bytes all, list(16), blocks;
    std::vector<Bytes> parts;
    for (const auto& f : files) add(all, f.second);
    for (size_t at = 0; at < all.size(); at += 1000) parts.emplace_back(all.begin() + std::ptrdiff_t(at), all.begin() + std::ptrdiff_t(std::min(at + 1000, all.size())));
    put(list, parts.size(), 4, true);
    for (const Bytes& part : parts) { const Bytes one = isPacked ? lz4(part) : part; put(list, part.size(), 4, true); put(list, one.size(), 4, true); put(list, isPacked ? 3 : 0, 2, true); add(blocks, one); }
    put(list, files.size(), 4, true);
    size_t at = 0;
    for (const auto& [name, data] : files) { put(list, at, 8, true); put(list, data.size(), 8, true); put(list, 4, 4, true); text(list, name, true); at += data.size(); }
    const Bytes head = isPacked ? lz4(list) : list;
    Bytes out;
    text(out, "UnityFS", true); put(out, 6, 4, true); text(out, "5.x.x", true); text(out, "5.6.4p1", true);
    put(out, 0, 8, true); put(out, head.size(), 4, true); put(out, list.size(), 4, true); put(out, (isPacked ? 3 : 0) | 0x40, 4, true);
    add(out, head); add(out, blocks);
    return out;
}

struct Folder {
    std::string path = (fs::temp_directory_path() / ("hvm-museum-" + std::to_string(::getpid()))).string();
    Folder() { fs::remove_all(path); fs::create_directories(path); }
    ~Folder() { std::error_code e; fs::remove_all(path, e); }
    void write(const std::string& name, const Bytes& d) const { std::ofstream(path + "/" + name, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size())); }
    Bytes read(const std::string& name) const { std::ifstream f(path + "/" + name, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
    // What the app does with a change: the file stays as long as it is.
    bool change(const std::string& name, const std::vector<Museum::Patch>& patches) const {
        Bytes d = read(name);
        for (const auto& p : patches) { if (p.at > d.size() || p.bytes.size() > d.size() - p.at) return false; std::copy(p.bytes.begin(), p.bytes.end(), d.begin() + std::ptrdiff_t(p.at)); }
        write(name, d);
        return !patches.empty();
    }
    std::string at(const Found& f) const { return path + "/" + f.file; }
};
// The most memory this program has had since `forget`, in megabytes. 0 where the system doesn't tell.
size_t mostMemory() {
    std::ifstream f("/proc/self/status");
    for (std::string line; std::getline(f, line);) if (line.starts_with("VmHWM:")) return size_t(std::strtoull(line.c_str() + 6, nullptr, 10)) >> 10;
    return 0;
}
bool forget() {
#ifdef __GLIBC__
    ::malloc_trim(0);   // what earlier checks let go would be taken again unseen
#endif
    std::ofstream f("/proc/self/clear_refs"); return bool(f << 5 << std::flush);
}

const Found* named(const Museum::Look& look, const std::string& name) { for (const Found& f : look.found) if (f.name == name) return &f; return nullptr; }

} // namespace

int runMuseumTests(const std::function<void(bool, const char*)>& check) {
    const Folder folder;
    const Graphics::Image one = painted(32, 16, 0), other = painted(32, 16, 1);
    const Bytes tone = wave(0.5, 22050, 9000), quiet = wave(0.3, 22050, 3000);
    const Bytes png = Graphics::encodePng(one);
    std::vector<std::pair<std::string, Bytes>> made;   // every kind of file below, for the damaged copies at the end
    const auto keep = [&](const std::string& name, const Bytes& d) { folder.write(name, d); made.emplace_back(name, d); };
    // A picture out of the file, another into it, out again, and all of it taken back.
    const auto swaps = [&](const Found* f, const Graphics::Image& was, const Graphics::Image& becomes) {
        if (!f || f->isFixed || !alike(Museum::picture(folder.at(*f), f->piece), was)) return false;
        const Bytes before = folder.read(f->file);
        const auto back = Museum::asItIs(folder.at(*f), f->piece);
        const bool done = folder.change(f->file, Museum::put(folder.at(*f), f->piece, becomes)) && alike(Museum::picture(folder.at(*f), f->piece), becomes) && folder.read(f->file).size() == before.size();
        const bool undone = folder.change(f->file, back) && folder.read(f->file) == before;
        folder.write(f->file, before);
        return done && undone;
    };
    const auto swapsSound = [&](const Found* f, int was, const Bytes& becomes, int is) {
        if (!f || f->isFixed || std::abs(loudest(Museum::file(folder.at(*f), f->piece)) - was) > was / 5) return false;
        const Bytes before = folder.read(f->file);
        const auto back = Museum::asItIs(folder.at(*f), f->piece);
        const bool done = folder.change(f->file, Museum::put(folder.at(*f), f->piece, std::span<const uint8_t>(becomes))) && std::abs(loudest(Museum::file(folder.at(*f), f->piece)) - is) <= is / 5 && folder.read(f->file).size() == before.size();
        const bool undone = folder.change(f->file, back) && folder.read(f->file) == before;
        folder.write(f->file, before);
        return done && undone;
    };

    const auto shorter = [&](const Found& f) {   // twelve frames where more were
        const Bytes before = folder.read(f.file);
        Bytes twelve = mp3(12);
        const bool done = folder.change(f.file, Museum::put(folder.at(f), f.piece, std::span<const uint8_t>(twelve)));
        const Bytes now = Museum::file(folder.at(f), f.piece);
        twelve.resize(now.size());
        folder.write(f.file, before);
        return done && now.size() > 12 * 417 && now == twelve;
    };

    // ---- Unity 4, in both orders of bytes: a texture with figures, a sound in the file beside it, a picture as text.
    for (const bool big : {false, true}) {
        Unity u{9, "4.6.9f1", big, {}};
        u.objects.push_back({28, 1, texture4(u, "sheet", one)});
        u.objects.push_back({213, 2, sprite4(u, "coin", 1, 0, 0, 16, 8)});
        u.objects.push_back({213, 3, sprite4(u, "nowhere", 77, 0, 0, 16, 8)});
        Bytes clip;
        u.counted(clip, "jump");
        for (const int v : {5, 14, 1, 1}) u.number(clip, uint32_t(v));   // 14, as a length, would just fit too
        u.number(clip, tone.size()); u.number(clip, 64);                // its size, and where it is in "….resS"
        u.objects.push_back({83, 4, clip});
        Bytes said;
        u.counted(said, "page"); u.data(said, png); u.counted(said, "");
        u.objects.push_back({49, 5, said});
        Bytes beside(64, 0x11);
        add(beside, tone);
        folder.write("shared.assets.resS", beside);
        if (big) folder.write("shared.assets", u.file()); else keep("shared.assets", u.file());
        const auto look = Museum::look(folder.path, {"shared.assets", "shared.assets.resS"});
        const Found *sheet = named(look, "sheet"), *jump = named(look, "jump"), *page = named(look, "page");
        check(look.found.size() == 3 && !look.unread && sheet && sheet->type == "texture" && sheet->width == 32 && sheet->height == 16 && jump && std::abs(jump->seconds - 0.5) < 0.01 && page && page->type == "png",
              big ? "the same from a file with the large end first" : "a Unity 4 file: its texture, its sound in the file beside it, and its text that is a picture");
        check(sheet && sheet->figures.size() == 1 && sheet->figures[0].name == "coin" && sheet->figures[0].place.y == 8 && sheet->figures[0].place.w == 16 && sheet->figures[0].place.h == 8,
              "a figure is found on its texture, counted from the top");
        check(swaps(sheet, one, other) && swaps(page, one, one) && swapsSound(jump, 9000, quiet, 3000), "each comes out as it is, and another one fits in its place");
        if (jump) check(jump->file == "shared.assets.resS" && Museum::file(folder.at(*jump), jump->piece) == tone, "a sound that is a file in there comes out as that file");
    }
    // ---- Unity 5: data in files of their own, sounds as FMOD's banks. Then the same in a bundle, packed and not.
    {
        Unity u{17, "5.6.4p1", false, {}};
        const Bytes pixels = packed4444(one), bank = fsb5(tone, 5);
        const auto texture = [&](const std::string& in, size_t bytes) {
            Bytes out;
            u.counted(out, "sky");
            for (const int v : {32, 16, int(pixels.size()), 13, 1, 0, 1, 2, 1, 1, 0, 0, 0, 1}) u.number(out, uint32_t(v));
            u.number(out, 0);                                          // nothing here
            u.number(out, 16); u.number(out, bytes); u.counted(out, in);
            return out;
        };
        const auto clip = [&](const std::string& in) {
            Bytes out;
            u.counted(out, "hit");
            for (const int v : {0, 1, 22050, 16}) u.number(out, uint32_t(v));
            real(out, 0.5f);
            for (int i = 0; i < 4; ++i) u.number(out, 0);
            u.counted(out, in); u.number(out, 0, 8); u.number(out, bank.size(), 8); u.number(out, 1);
            return out;
        };
        Bytes beside(16, 0x22);
        add(beside, pixels);
        u.objects = {{28, 10, texture("level0.resS", pixels.size())}, {83, 11, clip("level0.resource")}};
        keep("level0", u.file());
        folder.write("level0.resS", beside); folder.write("level0.resource", bank);
        const auto look = Museum::look(folder.path, {"level0", "level0.resS", "level0.resource"});
        const Found *sky = named(look, "sky"), *hit = named(look, "hit");
        check(look.found.size() == 2 && sky && sky->file == "level0.resS" && swaps(sky, one, other), "a Unity 5 texture that lies in another file is found and changed there");
        check(hit && hit->type == "wav" && std::abs(hit->seconds - 0.5) < 0.01 && swapsSound(hit, 9000, quiet, 3000), "and a sound in its sound bank");
        {
            // It says that a hundred megabytes belong to it. No picture of this size is that long, with all of its smaller versions.
            u.objects = {{28, 10, texture("long.resS", 100u << 20)}};
            folder.write("long", u.file()); folder.write("long.resS", beside);
            fs::resize_file(folder.path + "/long.resS", 16 + (100u << 20));
            const bool isMeasured = forget();
            const size_t before = mostMemory();
            const auto found = Museum::look(folder.path, {"long", "long.resS"});
            const Found* f = named(found, "sky");
            check(f && f->bytes < 4096 && alike(Museum::picture(folder.at(*f), f->piece), one) && (!isMeasured || mostMemory() < before + 48), "a texture that says it is a hundred megabytes long is read as far as it goes");
            check(f && Museum::picture(folder.at(*f), f->piece.substr(0, f->piece.rfind('+')) + "+999999999999") == nullptr, "and nothing is so long that it takes all memory");
            fs::resize_file(folder.path + "/long.resS", 220u << 20);
            check(Museum::file(folder.path + "/long.resS", "-f0.0.0.0@16+" + std::to_string(170u << 20)).empty() && Museum::asItIs(folder.path + "/long.resS", "-f0.0.0.0@16+" + std::to_string(170u << 20)).empty(), "not even when all of it is there");
            check(Museum::file(folder.path + "/long.resS", "-f0.0.0.0@16+" + std::to_string(pixels.size())) == pixels, "a piece of the usual size is");
        }

        u.objects = {{28, 10, texture("archive:/CAB-1/CAB-1.resS", pixels.size())}, {83, 11, clip("archive:/CAB-1/CAB-1.resource")}};
        for (const bool isPacked : {false, true}) {
            const std::string name = isPacked ? "packed.unity3d" : "plain.unity3d";
            keep(name, bundle({{"CAB-1", u.file()}, {"CAB-1.resS", beside}, {"CAB-1.resource", bank}}, isPacked));
            const auto in = Museum::look(folder.path, {name});
            const Found *picture = named(in, "sky"), *sound = named(in, "hit");
            check(in.found.size() == 2 && picture && sound && (isPacked ? picture->isFixed && sound->isFixed && alike(Museum::picture(folder.at(*picture), picture->piece), one) && loudest(Museum::file(folder.at(*sound), sound->piece)) > 7000 &&
                      Museum::put(folder.at(*picture), picture->piece, other).empty() && Museum::put(folder.at(*sound), sound->piece, std::span<const uint8_t>(quiet)).empty()
                  : swaps(picture, one, other) && swapsSound(sound, 9000, quiet, 3000)),
                  isPacked ? "from a packed bundle they can be taken, and are said to be fixed" : "in a bundle that isn't packed they can be changed too");
            if (!isPacked || !picture) continue;
            // It stays open for the next look, but not when another one lies there by then.
            const std::string path = folder.at(*picture), piece = picture->piece;
            Bytes beside2(16, 0x22);
            add(beside2, packed4444(other));
            folder.write(name, bundle({{"CAB-1", u.file()}, {"CAB-1.resS", beside2}, {"CAB-1.resource", bank}, {"more", Bytes(500, 1)}}, true));
            const auto again = Museum::look(folder.path, {name});
            const Found* now = named(again, "sky");
            check(now && alike(Museum::picture(path, now->piece), other), "a bundle that was replaced isn't mixed up with the one that was open");
            Museum::forget();
            check(now && alike(Museum::picture(path, now->piece), other), "and it can be let go at any time");
        }
    }
    // ---- Two bundles that name their files alike: each figure stays on its own bundle's texture. One of a third bundle's is found by the name of its file.
    {
        for (const auto& [name, figure, cab] : {std::tuple{"red.unity3d", "apple", "CAB-1"}, std::tuple{"blue.unity3d", "berry", "CAB-1"}, std::tuple{"green.unity3d", "leaf", "CAB-2"}}) {
            Unity u{9, "4.6.9f1", false, {}};
            u.objects = {{28, 1, texture4(u, std::string(figure) + "s", one)}, {213, 2, sprite4(u, figure, 1, 0, 0, 16, 8)}};
            folder.write(name, bundle({{cab, u.file()}}, false));
        }
        Unity u{9, "4.6.9f1", false, {}};
        u.others = {"archive:/CAB-2/CAB-2", "archive:/CAB-1/CAB-1"};
        u.objects = {{213, 2, sprite4(u, "twig", 1, 16, 0, 16, 8, 1)}, {213, 3, sprite4(u, "either", 1, 16, 0, 16, 8, 2)}};
        folder.write("figures.unity3d", bundle({{"CAB-3", u.file()}}, false));
        const auto look = Museum::look(folder.path, {"red.unity3d", "blue.unity3d", "green.unity3d", "figures.unity3d"});
        const auto on = [&](const std::string& name) { std::string all; if (const Found* f = named(look, name)) for (const auto& one : f->figures) all += one.name + " "; return all; };
        check(on("apples") == "apple " && on("berrys") == "berry ", "bundles whose files have the same names keep their figures apart");
        check(on("leafs") == "leaf twig ", "and a figure finds its texture in another bundle, when only one can be meant");
    }
    // ---- A damaged bundle: a block of a thousand bytes, and 96 MB in the file for it. Nothing of it is copied.
    {
        const uint32_t much = 96u << 20;
        Bytes list(16), d;
        put(list, 1, 4, true); put(list, 1000, 4, true); put(list, much, 4, true); put(list, 0, 2, true);
        put(list, 1, 4, true); put(list, 0, 8, true); put(list, 1000, 8, true); put(list, 4, 4, true); text(list, "CAB-1", true);
        text(d, "UnityFS", true); put(d, 6, 4, true); text(d, "5.x.x", true); text(d, "5.6.4p1", true);
        put(d, 0, 8, true); put(d, list.size(), 4, true); put(d, list.size(), 4, true); put(d, 0x40, 4, true);
        add(d, list);
        folder.write("damaged.unity3d", d);
        fs::resize_file(folder.path + "/damaged.unity3d", d.size() + much);
        const bool isMeasured = forget();
        const size_t before = mostMemory();
        const bool isEmpty = Museum::look(folder.path, {"damaged.unity3d"}).found.empty();
        check(isEmpty && (!isMeasured || mostMemory() < before + 48), "a block that is longer than it says isn't taken into memory");
        fs::remove(folder.path + "/damaged.unity3d");
    }
    // ---- A large Unity file that was cut into parts.
    {
        Unity u{9, "4.6.9f1", false, {}};
        u.objects = {{28, 1, texture4(u, "first", one)}, {28, 2, texture4(u, "second", other)}, {28, 3, texture4(u, "third", one)}};
        const Bytes d = u.file();
        const size_t cut = d.size() * 2 / 3 - 300;   // inside the second one
        folder.write("level1.split0", Bytes(d.begin(), d.begin() + std::ptrdiff_t(cut)));
        folder.write("level1.split1", Bytes(d.begin() + std::ptrdiff_t(cut), d.end()));
        const auto look = Museum::look(folder.path, {"level1.split0", "level1.split1"});
        const Found *first = named(look, "first"), *second = named(look, "second"), *third = named(look, "third");
        check(look.found.size() == 3 && first && first->file == "level1.split0" && swaps(first, one, other) && third && third->file == "level1.split1" && swaps(third, one, other), "a file in parts: what lies in one part can be changed there");
        check(second && second->isFixed && alike(Museum::picture(folder.at(*second), second->piece), other), "what is cut in two can be looked at");
    }
    // ---- Archives.
    {
        const std::string list = "<plist><dict></dict></plist>";
        const Bytes sheet(list.begin(), list.end());
        keep("res.zip", zip({{"art/one.png", png, true}, {"art/two.png", png, false}, {"jump.wav", tone, true}, {"song.mp3", mp3(20), false}, {"art/one.plist", sheet, true}, {"readme.md", sheet, false}}));
        const auto look = Museum::look(folder.path, {"res.zip"});
        const Found *first = named(look, "art/one.png"), *second = named(look, "art/two.png"), *jump = named(look, "jump.wav"), *song = named(look, "song.mp3"), *plist = named(look, "art/one.plist");
        check(look.found.size() == 5 && first && second && jump && song && song->type == "mp3" && plist && plist->kind == Found::Kind::List && Museum::file(folder.at(*plist), plist->piece) == sheet,
              "an archive of the game's: its pictures, sounds and lists of figures");
        const auto within = [&](const Found* f, size_t size) { return f && Museum::file(folder.at(*f), f->piece, size).size() == size && Museum::file(folder.at(*f), f->piece, size - 1).empty() && Museum::file(folder.at(*f), f->piece, 0).empty(); };
        check(within(plist, sheet.size()) && within(jump, tone.size()) && within(song, mp3(20).size()), "and nothing that is longer than what there is room for, packed or not");
        check(song && shorter(*song), "a shorter song, with nothing of the old one behind it");
        const Graphics::Image flat = [] { Graphics::Image p; p.width = 32; p.height = 16; p.opaque = true; for (int i = 0; i < 512; ++i) for (const int v : {9, 200, 90, 255}) p.rgba.push_back(uint8_t(v)); return p; }();
        check(swaps(first, one, flat) && swaps(second, one, flat) && swapsSound(jump, 9000, quiet, 3000), "each can be changed");
        bool whole = first && jump && folder.change("res.zip", Museum::put(folder.at(*first), first->piece, flat)) && folder.change("res.zip", Museum::put(folder.at(*jump), jump->piece, std::span<const uint8_t>(quiet)));
        try { const Loader::ZipReader again(folder.path + "/res.zip"); for (const auto& e : again.entries()) whole = whole && again.read(e).size() == e.size; whole = whole && again.entries().size() == 6; } catch (const Loader::ZipError&) { whole = false; }
        const Bytes now = folder.read("res.zip");   // what stands before the first entry is what stands in the list
        const auto line = std::search(now.begin(), now.end(), std::begin("PK\1\2"), std::end("PK\1\2") - 1);
        check(whole && now.end() - line > 28 && std::equal(now.begin() + 14, now.begin() + 26, line + 16), "and the archive's own checks still say that all is well");
        const auto noise = [] { Graphics::Image p = painted(32, 16, 0); std::mt19937 r(5); for (size_t i = 0; i < p.rgba.size(); ++i) if (i % 4 != 3) p.rgba[i] = uint8_t(r()); return p; }();
        const Bytes before = folder.read("res.zip");
        const auto patches = first ? Museum::put(folder.at(*first), first->piece, noise) : std::vector<Museum::Patch>{};
        check(first && patches.empty() && folder.read("res.zip") == before, "a picture that can't be packed as small as the old one is refused");
        // Two names for the same bytes: each has a check of its own in the list, so with one of them changed the other is damaged.
        Bytes two = zip({{"one.png", png, false}, {"two.png", png, false}, {"three.png", png, false}});
        const auto listed = std::search(two.begin(), two.end(), std::begin("PK\1\2"), std::end("PK\1\2") - 1) - two.begin();
        const size_t next = size_t(listed) + 46 + 7 + 42;
        for (size_t i = 0; i < 4; ++i) two[next + i] = 0;   // where the second one lies: at the first one's place
        keep("two.zip", two);
        const auto both = Museum::look(folder.path, {"two.zip"});
        const Found *onePng = named(both, "one.png"), *twoPng = named(both, "two.png"), *three = named(both, "three.png");
        check(onePng && twoPng && three && onePng->piece == twoPng->piece && onePng->isFixed && twoPng->isFixed && !three->isFixed && alike(Museum::picture(folder.at(*twoPng), twoPng->piece), one), "two names for one picture are shown, and can't be changed");
        check(onePng && Museum::put(folder.at(*onePng), onePng->piece, flat).empty() && three && swaps(three, one, flat), "not even by who tries, and the third one can");
        // What the first one says behind it is the start of the second one's head: its check is the mark of a head.
        Bytes large = png;
        large.resize(65536 - 4);
        const uint32_t so = uint32_t(::crc32(0, large.data(), uInt(large.size())));
        const auto withEnd = [&](uint32_t v) { Bytes four; put(four, v); return uint32_t(::crc32(so, four.data(), 4)); };
        uint32_t end = 0, missing = withEnd(0) ^ 0x04034B50;
        std::array<uint32_t, 32> does{}, is{};   // each last bit of the check, and what makes only that one
        for (int bit = 0; bit < 32; ++bit) {
            uint32_t v = uint32_t(1) << bit, made = withEnd(v) ^ withEnd(0);
            for (int i = 31; i >= 0; --i) if (made >> i & 1) { if (!does[size_t(i)]) { does[size_t(i)] = made; is[size_t(i)] = v; break; } made ^= does[size_t(i)]; v ^= is[size_t(i)]; }
        }
        for (int i = 31; i >= 0; --i) if (missing >> i & 1) { missing ^= does[size_t(i)]; end ^= is[size_t(i)]; }
        put(large, end);
        const Bytes apart = zip({{"one.png", large, false}, {"two.png", png, false}, {"three.png", png, false}});
        const size_t behind = 30 + 7 + large.size();
        Bytes into(apart.begin(), apart.begin() + std::ptrdiff_t(behind));
        into[6] |= 8;
        for (const uint32_t v : {0x04034B50u, 65536u, 65536u}) put(into, v);
        into.insert(into.end(), apart.begin() + std::ptrdiff_t(behind + 12), apart.end());   // as long as before: the second one starts where it did
        into[size_t(std::search(into.begin() + std::ptrdiff_t(behind), into.end(), std::begin("PK\1\2"), std::end("PK\1\2") - 1) - into.begin()) + 8] |= 8;
        keep("into.zip", into);
        const auto close = Museum::look(folder.path, {"into.zip"});
        const Found *aPng = named(close, "one.png"), *bPng = named(close, "two.png"), *cPng = named(close, "three.png");
        check(withEnd(end) == 0x04034B50 && aPng && bPng && cPng && aPng->isFixed && bPng->isFixed && !cPng->isFixed, "an entry that starts in what another one says behind it");
        check(aPng && Museum::put(folder.at(*aPng), aPng->piece, flat).empty() && cPng && swaps(cPng, one, flat), "isn't damaged through that one either");
        // The last one reaches into the list, over what the first one's line there says. All that it has, its check covers.
        const auto reaches = [](Bytes in, size_t line, size_t start, uint32_t length) {
            Bytes says;
            put(says, uint32_t(::crc32(0, &in[start], uInt(length))));
            put(says, length);
            put(says, length);
            std::copy(says.begin(), says.end(), in.begin() + std::ptrdiff_t(line + 16));
            return in;
        };
        const Bytes three3 = zip({{"one.png", png, false}, {"two.png", png, false}, {"six.png", png, false}});
        const size_t lines = size_t(std::search(three3.begin(), three3.end(), std::begin("PK\1\2"), std::end("PK\1\2") - 1) - three3.begin()), each = 46 + 7;
        keep("long.zip", reaches(three3, lines + 2 * each, lines - png.size(), uint32_t(png.size()) + 40));
        const auto far1 = Museum::look(folder.path, {"long.zip"});
        const Found *aLong = named(far1, "one.png"), *bLong = named(far1, "two.png"), *cLong = named(far1, "six.png");
        check(aLong && bLong && cLong && aLong->isFixed && !bLong->isFixed && cLong->isFixed, "an entry that reaches into the archive's list");
        check(aLong && cLong && Museum::put(folder.at(*aLong), aLong->piece, flat).empty() && Museum::asItIs(folder.at(*aLong), aLong->piece).empty() && Museum::put(folder.at(*cLong), cLong->piece, flat).empty() && swaps(bLong, one, flat), "isn't damaged by the one whose line that is, nor the list by it");
        // An archive's end can stand before its list, which is in the comment then, and be a part of an entry.
        const size_t over = three3.size() - 22;
        Bytes turned(three3.begin(), three3.begin() + std::ptrdiff_t(lines)), behindIt;
        turned.insert(turned.end(), three3.begin() + std::ptrdiff_t(over), three3.end());
        put(behindIt, uint32_t(lines + 22));
        std::copy(behindIt.begin(), behindIt.end(), turned.end() - 6);
        turned[turned.size() - 2] = uint8_t(3 * each);
        turned.insert(turned.end(), three3.begin() + std::ptrdiff_t(lines), three3.begin() + std::ptrdiff_t(over));
        keep("turned.zip", turned);
        keep("over.zip", reaches(turned, lines + 22 + 2 * each, lines - png.size(), uint32_t(png.size()) + 22));
        const auto asUsual = Museum::look(folder.path, {"turned.zip"}), overIt = Museum::look(folder.path, {"over.zip"});
        const Found *aOver = named(overIt, "one.png"), *cOver = named(overIt, "six.png");
        check(swaps(named(asUsual, "six.png"), one, flat) && swaps(aOver, one, flat) && cOver && cOver->isFixed && Museum::put(folder.at(*cOver), cOver->piece, flat).empty(), "nor is the archive's end");
        // The list's first line around that end: its name reaches over it, so that its check and sizes lie just before it, or in it.
        const auto number = [](Bytes& in, size_t place, uint64_t v, size_t n) { for (size_t i = 0; i < n; ++i) in[place + i] = uint8_t(v >> (8 * i)); };
        const Bytes single = zip({{"one.png", png, false}});
        const size_t its = single.size() - 22 - 46 - 7;
        Bytes around(single.begin(), single.begin() + std::ptrdiff_t(its) + 46);
        around.resize(around.size() + 30, 'x');
        std::copy(single.end() - 22, single.end(), around.end() - 26);
        number(around, its + 28, 30, 2);
        number(around, around.size() - 26 + 12, 76, 4);
        number(around, around.size() - 26 + 20, 4, 2);
        keep("around.zip", around);
        const auto inIt = Museum::look(folder.path, {"around.zip"});
        check(inIt.found.size() == 1 && inIt.found[0].isFixed && Museum::put(folder.at(inIt.found[0]), inIt.found[0].piece, flat).empty(), "nor one whose line in the list holds that end");
        // Sizes that stand in the extra data, as in very large archives.
        Bytes huge(single.begin(), single.begin() + std::ptrdiff_t(its) + 46 + 7), extra;
        const uint32_t length = uint32_t(png.size());
        put(extra, 1, 2); put(extra, 16, 2); put(extra, length, 8); put(extra, length, 8);
        number(huge, its + 20, ~0u, 4);
        number(huge, its + 24, ~0u, 4);
        number(huge, its + 30, extra.size(), 2);
        add(huge, extra);
        huge.insert(huge.end(), single.end() - 22, single.end());
        number(huge, huge.size() - 22 + 12, 46 + 7 + extra.size(), 4);
        keep("huge.zip", huge);
        const auto inHuge = Museum::look(folder.path, {"huge.zip"});
        check(inHuge.found.size() == 1 && inHuge.found[0].width && inHuge.found[0].isFixed && Museum::put(folder.at(inHuge.found[0]), inHuge.found[0].piece, flat).empty(), "nor one whose sizes stand somewhere else");
        // Its list is damaged, so what is in it is looked for byte by byte. That can be seen, but isn't changed.
        Bytes torn = single;
        torn[its] = 0;
        keep("torn.zip", torn);
        const auto inTorn = Museum::look(folder.path, {"torn.zip"});
        check(inTorn.found.size() == 1 && inTorn.found[0].width && inTorn.found[0].isFixed && Museum::put(folder.at(inTorn.found[0]), inTorn.found[0].piece, flat).empty() && Museum::asItIs(folder.at(inTorn.found[0]), inTorn.found[0].piece).empty(), "and an archive that can't be read is only looked at");
    }
    // ---- Archives as others write them, and such as nobody should.
    {
        // Its check and its sizes behind the entry: Java and the Mac's Finder write them so. And a comment that shows the list again.
        const auto streamed = [&](bool hasMark, bool isPacked) {
            const Bytes whole = zip({{"one.png", png, isPacked}, {"readme.md", Bytes(3000, 9), true}});
            const size_t list = size_t(std::search(whole.begin(), whole.end(), std::begin("PK\1\2"), std::end("PK\1\2") - 1) - whole.begin());
            const size_t packed = size_t(whole[18] | whole[19] << 8), behind = 30 + 7 + packed;
            Bytes says(whole.begin() + 14, whole.begin() + 26), out(whole.begin(), whole.begin() + std::ptrdiff_t(behind));
            out[6] |= 8;
            std::fill(out.begin() + 14, out.begin() + 26, 0);
            if (hasMark) put(out, 0x08074B50);
            add(out, says);
            const size_t moved = out.size() - behind;
            out.insert(out.end(), whole.begin() + std::ptrdiff_t(behind), whole.begin() + std::ptrdiff_t(list));
            const size_t at = out.size();
            out.insert(out.end(), whole.begin() + std::ptrdiff_t(list), whole.end());
            out[at + 8] |= 8;
            const auto number = [&](size_t place, uint32_t v) { for (size_t i = 0; i < 4; ++i) out[place + i] = uint8_t(v >> (8 * i)); };
            number(at + 46 + 7 + 42, uint32_t(behind + moved));            // where the second one starts now
            number(out.size() - 6, uint32_t(at));
            const Bytes again(out.begin() + std::ptrdiff_t(at), out.begin() + std::ptrdiff_t(at + 46 + 7));
            out[out.size() - 2] = uint8_t(again.size());
            add(out, again);
            return out;
        };
        const Graphics::Image flat = [] { Graphics::Image p; p.width = 32; p.height = 16; p.opaque = true; for (int i = 0; i < 512; ++i) for (const int v : {9, 200, 90, 255}) p.rgba.push_back(uint8_t(v)); return p; }();
        for (const bool hasMark : {false, true}) for (const bool isPacked : {true, false}) {
            keep("streamed.zip", streamed(hasMark, isPacked));
            const auto look = Museum::look(folder.path, {"streamed.zip"});
            const Found* f = named(look, "one.png");
            const bool can = f && swaps(f, one, flat);
            bool whole = f && folder.change("streamed.zip", Museum::put(folder.at(*f), f->piece, flat));
            uint32_t packed = 0;
            try { const Loader::ZipReader again(folder.path + "/streamed.zip"); for (const auto& e : again.entries()) whole = whole && again.read(e).size() == e.size; packed = uint32_t(again.entries()[0].compressedSize); } catch (const Loader::ZipError&) { whole = false; }
            const Bytes now = folder.read("streamed.zip");
            const auto line = std::search(now.begin(), now.end(), std::begin("PK\1\2"), std::end("PK\1\2") - 1);
            const auto says = now.begin() + 37 + std::ptrdiff_t(packed) + (hasMark ? 4 : 0);
            check(can && whole && now.end() - line > 28 && now.end() - says > 12 && std::equal(says, says + 12, line + 16) && std::count(now.begin() + 14, now.begin() + 26, 0) == 12,
                  "an archive with its checks behind the entries is changed there, and in its own list, not in its comment");
        }
        // A place far past the end of everything, and one that claims more than it has.
        Bytes far = zip({{"one.png", png, false}});
        const size_t list = size_t(std::search(far.begin(), far.end(), std::begin("PK\1\2"), std::end("PK\1\2") - 1) - far.begin());
        std::fill(far.begin() + std::ptrdiff_t(list + 42), far.begin() + std::ptrdiff_t(list + 46), 0xFF);
        Bytes extra; put(extra, 1, 2); put(extra, 8, 2); put(extra, ~uint64_t(0) - 29, 8);
        far[list + 30] = 12;
        far.insert(far.begin() + std::ptrdiff_t(list + 46 + 7), extra.begin(), extra.end());
        far[far.size() - 10] = uint8_t(far[far.size() - 10] + 12);
        keep("far.zip", far);
        check(Museum::look(folder.path, {"far.zip"}).found.empty(), "an entry that says it lies past the end of all numbers");
        Bytes more = zip({{"a.png", Bytes{0x89}, false}});
        const size_t its = size_t(std::search(more.begin(), more.end(), std::begin("PK\1\2"), std::end("PK\1\2") - 1) - more.begin());
        more[its + 24] = 32;
        for (const int by : {1, 2}) { Bytes short1 = more; short1[its + 20] = uint8_t(by); keep("more.zip", short1); check(Museum::look(folder.path, {"more.zip"}).found.empty(), "one that says it is longer than what lies there"); }
        Bytes endless = zip({{"one.png", png, false}});                    // the list itself, as long as all numbers
        Bytes tail; put(tail, 0x06064B50); put(tail, 44, 8); put(tail, 45, 2); put(tail, 45, 2); put(tail, 0, 8); put(tail, 1, 8); put(tail, 1, 8); put(tail, ~uint64_t(0), 8); put(tail, 1, 8);
        const size_t end = endless.size() - 22;
        put(tail, 0x07064B50); put(tail, 0); put(tail, end, 8); put(tail, 1);
        endless.insert(endless.begin() + std::ptrdiff_t(end), tail.begin(), tail.end());
        std::fill(endless.end() - 12, endless.end() - 2, 0xFF);
        keep("endless.zip", endless);
        check(Museum::look(folder.path, {"endless.zip"}).found.size() < 2, "and a list that says so");
    }
    // ---- A pack of the game's own kind: ordinary files, somewhere in it.
    {
        Bytes jpg{0xFF, 0xD8, 0xFF, 0xDB, 0, 67, 0};
        jpg.insert(jpg.end(), 64, 1);
        const uint8_t rest[] = {0xFF, 0xC0, 0, 11, 8, 0, 8, 0, 8, 1, 1, 0x11, 0,   0xFF, 0xC4, 0, 20, 0x00, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                0xFF, 0xC4, 0, 20, 0x10, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,   0xFF, 0xDA, 0, 8, 1, 1, 0, 0, 63, 0, 0x3F, 0xFF, 0xD9};
        jpg.insert(jpg.end(), std::begin(rest), std::end(rest));
        Bytes pack(100, 0x33);
        add(pack, png); pack.resize(pack.size() + 7, 0x44); add(pack, tone); add(pack, mp3(30)); pack.resize(pack.size() + 9, 0x55); add(pack, jpg);
        keep("data.pak", pack);
        const auto look = Museum::look(folder.path, {"data.pak"});
        std::vector<std::string> types;
        for (const Found& f : look.found) types.push_back(f.type);
        check(types == std::vector<std::string>{"png", "wav", "mp3", "jpg"}, "a pack of the game's own kind: what lies in it, and a photo that is its very end");
        check(look.found.size() == 4 && Museum::file(folder.at(look.found[2]), look.found[2].piece) == mp3(30) && swaps(&look.found[0], one, one) && swapsSound(&look.found[1], 9000, quiet, 3000), "taken out and changed");
        check(look.found.size() == 4 && !Museum::put(folder.at(look.found[2]), look.found[2].piece, std::span<const uint8_t>(mp3(12))).empty() && Museum::put(folder.at(look.found[2]), look.found[2].piece, std::span<const uint8_t>(mp3(40))).empty() &&
                  Museum::put(folder.at(look.found[2]), look.found[2].piece, std::span<const uint8_t>(wave(0.05, 8000, 500))).empty(), "a packed sound gives way only to a shorter one of its kind");
        check(look.found.size() == 4 && shorter(look.found[2]), "and nothing of the old one is left behind it");
        folder.write("picture.bin", png); folder.write("noise.bin", [] { Bytes d(300000); std::mt19937 r(9); for (uint8_t& b : d) b = uint8_t(r()); return d; }());
        const auto more = Museum::look(folder.path, {"picture.bin", "noise.bin", "gone.bin"});
        check(more.found.size() == 1 && more.found[0].piece.empty() && more.found[0].file == "picture.bin", "a picture with another name is one, and noise is nothing");
    }
    // ---- Files made to be read over and over: thousands of things that each go on to the end of the file, or are all the same
    // bytes. What is really there is found, and it is over in a moment.
    const auto soon = [&](const std::vector<std::string>& names, const char* what, const std::function<bool(const Museum::Look&)>& isRight) {
        const auto start = std::chrono::steady_clock::now();
        const auto look = Museum::look(folder.path, names);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        check(isRight(look) && seconds < 4, (std::string(what) + ", in " + std::to_string(seconds) + " s").c_str());
        for (const auto& name : names) fs::remove(folder.path + "/" + name);
    };
    {
        // Each starts like a file of its kind, and its parts lead from one to the next.
        const auto chained = [&](const char* what, const std::function<void(Bytes&)>& unit, size_t times = 131072) {
            Bytes d(16, 1), each;
            add(d, png);
            unit(each);
            for (size_t i = 0; i < times; ++i) add(d, each);
            folder.write("made.dat", d);
            soon({"made.dat"}, what, [](const Museum::Look& look) { return look.found.size() == 1 && look.found[0].type == "png"; });
        };
        chained("a hundred thousand beginnings of a .png", [](Bytes& d) { text(d, "\x89PNG\r\n\x1A\n"); put(d, 20, 4, true); text(d, "IHDR"); put(d, 8, 4, true); put(d, 8, 4, true); d.resize(32, 1); });
        chained("of a .gif", [](Bytes& d) { text(d, "GIF89a"); d.resize(13); text(d, "!"); d.push_back(0xFE); d.push_back(31); d.resize(32, 1); });
        chained("of a .wav", [](Bytes& d) { text(d, "RIFF"); put(d, 99); text(d, "WAVEjunk"); put(d, 24); d.resize(32, 1); });
        chained("of an .ogg", [](Bytes& d) { text(d, "OggS"); d.push_back(0); d.push_back(2); d.resize(26); d.push_back(1); d.push_back(36); text(d, "\x01vorbis"); d.resize(64); });
        chained("of a .caf", [](Bytes& d) { text(d, "caff"); put(d, 1, 2, true); put(d, 0, 2); text(d, "desc"); put(d, 52, 8, true); d.resize(64, 1); });
        chained("of an .aif", [](Bytes& d) { text(d, "FORM"); put(d, 0); text(d, "AIFFjunk"); put(d, 24, 4, true); d.resize(32, 1); });
        {
            constexpr uint32_t kTimes = 100000, kFar = kTimes * 10;   // each says that its sound starts behind all of them, and there is nothing
            Bytes d(16, 1);
            add(d, png);
            for (uint32_t i = 0; i < kTimes; ++i) { text(d, "ID3"); put(d, 3, 3); for (const int by : {21, 14, 7, 0}) d.push_back(uint8_t(kFar >> by & 127)); }
            d.resize(d.size() + (4u << 20));
            folder.write("made.dat", d);
            soon({"made.dat"}, "of an .mp3", [](const Museum::Look& look) { return look.found.size() == 1; });
        }
        {
            // Banks of 65,536 sounds whose heads are the banks behind them. The last head is none.
            Bytes d(16, 1);
            add(d, png);
            for (int all = 0; all < 24; ++all) {
                constexpr uint32_t kTimes = 8000;
                for (uint32_t i = 0; i < kTimes; ++i) {
                    const size_t start = d.size();
                    const uint32_t behind = (kTimes - i) * 64 - 60;
                    text(d, "FSB5");
                    for (const uint32_t v : {1u, behind / 8 + 2, behind + 16, 0u, 0u, 2u}) put(d, v);
                    d.resize(start + 64);
                    d[start + 4] = 0; d[start + 16] = 0;
                }
                put(d, 1, 8); put(d, 0xFFFFFFFE); put(d, 0);
            }
            folder.write("made.dat", d);
            soon({"made.dat"}, "of a sound bank", [](const Museum::Look& look) { return !look.found.empty() && look.found[0].type == "png"; });
        }
        {
            // One bank: every other sound of it is all of its data.
            const Bytes song = mp3(20000);
            constexpr uint32_t kTimes = 65536;
            Bytes d;
            text(d, "FSB5");
            for (const size_t v : {size_t(1), size_t(kTimes), size_t(kTimes * 8), size_t(0), song.size() / 16 * 16, size_t(11)}) put(d, v);
            d.resize(60);
            for (uint32_t i = 0; i < kTimes; ++i) put(d, uint64_t(8) << 1 | uint64_t(i % 2 ? song.size() / 16 : 0) << 6 | uint64_t(1152) << 34, 8);
            add(d, song);
            folder.write("made.fsb", d);
            soon({"made.fsb"}, "a bank whose sounds are all the same one", [](const Museum::Look& look) { return !look.found.empty() && look.found[0].type == "mp3" && look.found.size() < 100; });
        }
        {
            // An archive in which all entries are one: four megabytes that start like a picture.
            Bytes much(4u << 20, 7);
            std::copy(png.begin(), png.begin() + 8, much.begin());
            // `packed`: how it lies there, if not as it is. `says`: how long it is said to be then.
            const auto oneAndMany = [&](const Bytes& many, const Bytes& packed, size_t says, size_t times) {
                Bytes d, list;
                const auto entry = [&](const std::string& name, const Bytes& in, size_t size, uint32_t check, bool isPacked, size_t at, bool isNew) {
                    Bytes same;
                    put(same, 20, 2); put(same, 0, 2); put(same, isPacked ? 8 : 0, 2); put(same, 0); put(same, check); put(same, in.size()); put(same, size); put(same, name.size(), 2); put(same, 0, 2);
                    if (isNew) { put(d, 0x04034B50); add(d, same); text(d, name); add(d, in); }
                    put(list, 0x02014B50); put(list, 20, 2); add(list, same); put(list, 0, 2); put(list, 0, 2); put(list, 0, 2); put(list, 0); put(list, at); text(list, name);
                };
                entry("one.png", png, png.size(), uint32_t(::crc32(0, png.data(), uInt(png.size()))), false, 0, true);
                const size_t at = d.size();
                const uint32_t check = uint32_t(::crc32(0, many.data(), uInt(many.size())));   // once: this is about how the museum reads it
                for (size_t i = 0; i < times; ++i) entry("all.png", packed.empty() ? many : packed, packed.empty() ? many.size() : says, check, !packed.empty(), at, !i);
                const size_t listed = d.size();
                add(d, list);
                put(d, 0x06054B50); put(d, 0); put(d, times + 1, 2); put(d, times + 1, 2); put(d, list.size()); put(d, listed); put(d, 0, 2);
                folder.write("made.zip", d);
            };
            const auto isOne = [](const Museum::Look& look) { return look.found.size() == 1 && look.found[0].name == "one.png"; };
            oneAndMany(much, {}, 0, 30000);
            soon({"made.zip"}, "an archive whose files are all the same one", isOne);
            // A megabyte that unpacks to 32 bytes of nothing, as its first parts are all empty ones.
            Bytes empty;
            for (int i = 0; i < 200000; ++i) { put(empty, 0, 3); put(empty, 0xFFFF, 2); }
            Bytes nothing = empty;
            nothing.push_back(1); put(nothing, 32, 2); put(nothing, 65535 - 32, 2); nothing.resize(nothing.size() + 32);
            oneAndMany(Bytes(32), nothing, 1u << 20, 60000);
            soon({"made.zip"}, "or are packed to a megabyte that is nothing", isOne);
            // With a picture behind them it is an ordinary file, only packed by somebody who is in no hurry.
            empty.push_back(1); put(empty, png.size(), 2); put(empty, 65535 - png.size(), 2); add(empty, png);
            oneAndMany(png, empty, png.size(), 1);
            soon({"made.zip"}, "a picture that is packed to far more than it is", [&](const Museum::Look& look) { return look.found.size() == 2 && look.found[1].name == "all.png" && alike(Museum::picture(folder.path + "/made.zip", look.found[1].piece), one); });
        }
        {
            // An archive with a list of seventeen megabytes: it isn't taken into memory. What lies in the archive as it is, is found all the same.
            Bytes d, list;
            for (int i = 0; i < 280; ++i) {
                Bytes same;
                put(same, 20, 2); put(same, 0, 4); put(same, 0); put(same, ::crc32(0, png.data(), uInt(png.size()))); put(same, png.size()); put(same, png.size()); put(same, 5, 2); put(same, 0, 2);
                if (!i) { put(d, 0x04034B50); add(d, same); text(d, "a.png"); add(d, png); }
                put(list, 0x02014B50); put(list, 20, 2); add(list, same); put(list, 60000, 2); put(list, 0, 2); put(list, 0, 2); put(list, 0); put(list, 0); text(list, "a.png");
                list.resize(list.size() + 60000, ' ');
            }
            const size_t listed = d.size();
            add(d, list);
            put(d, 0x06054B50); put(d, 0); put(d, 280, 2); put(d, 280, 2); put(d, list.size()); put(d, listed); put(d, 0, 2);
            folder.write("long.zip", d);
            bool isRead = false, isRefused = false;
            try { isRead = Loader::ZipReader(folder.path + "/long.zip").entries().size() == 280; } catch (const Loader::ZipError&) {}
            try { const Loader::ZipReader zip(folder.path + "/long.zip", list.size() - 1); } catch (const Loader::ZipError&) { isRefused = true; }
            check(isRead && isRefused, "an archive's list can be too long for who reads it");
            soon({"long.zip"}, "and is for the museum", [](const Museum::Look& look) { return look.found.size() == 1 && look.found[0].piece.starts_with("-f"); });
        }
        {
            // Unity's: twenty thousand sounds that are the same four megabytes, and as many figures on as many textures with one number.
            const Bytes song = mp3(10000);
            Unity u{9, "4.6.9f1", false, {}};
            for (int i = 0; i < 20000; ++i) {
                Bytes clip;
                u.counted(clip, "song");
                for (const int v : {5, 14, 1, 1}) u.number(clip, uint32_t(v));
                u.number(clip, song.size()); u.number(clip, 0);
                u.objects.push_back({83, i, clip});
            }
            folder.write("made.assets", u.file()); folder.write("made.assets.resS", song);
            soon({"made.assets", "made.assets.resS"}, "thousands of sounds that are the same one", [](const Museum::Look& look) { return !look.found.empty() && look.found[0].name == "song" && look.found.size() < 100; });
            u.objects.clear();
            const Bytes texture = texture4(u, "sheet", painted(8, 8, 0)), sprite = sprite4(u, "coin", 1, 0, 0, 8, 4);
            for (int i = 0; i < 40000; ++i) u.objects.push_back({28, 1, texture});
            for (int i = 0; i < 110000; ++i) u.objects.push_back({213, 1, sprite});
            folder.write("made.assets", u.file());
            soon({"made.assets"}, "thousands of textures with one number, and more figures than the museum has room for", [](const Museum::Look& look) { return look.found.size() == 20000 && look.found[0].figures.size() == 100000; });
            // Figures on textures that aren't there don't take the place of one that is, whichever comes first.
            u.objects.clear();
            const Bytes nowhere = sprite4(u, "nowhere", 77, 0, 0, 8, 4);
            for (int i = 0; i < 150000; ++i) u.objects.push_back({213, 2, nowhere});
            u.objects.push_back({213, 3, sprite});
            u.objects.push_back({28, 1, texture});
            folder.write("made.assets", u.file());
            soon({"made.assets"}, "one figure among very many that lie nowhere", [](const Museum::Look& look) { return look.found.size() == 1 && look.found[0].figures.size() == 1 && look.found[0].figures[0].name == "coin"; });
        }
        {
            // A bundle of twelve blocks that are eight megabytes each when they are unpacked, and sounds that lie in one after the other.
            constexpr size_t kBlock = 8u << 20;
            const auto zeros = [](size_t n) {   // one, the same again and again, and five at the end
                Bytes out{0x1F, 0, 1, 0};
                size_t left = n - 6 - 19;
                for (; left >= 255; left -= 255) out.push_back(255);
                out.push_back(uint8_t(left)); out.push_back(0x50); out.resize(out.size() + 5);
                return out;
            };
            Unity u{17, "5.6.4p1", false, {}};
            for (int i = 0; i < 6000; ++i) {
                Bytes clip;
                u.counted(clip, "hit");
                for (const int v : {0, 1, 22050, 16}) u.number(clip, uint32_t(v));
                real(clip, 0.5f);
                for (int j = 0; j < 4; ++j) u.number(clip, 0);
                u.counted(clip, "archive:/CAB-1/CAB-1.resource"); u.number(clip, uint64_t(i % 12) * kBlock + 64, 8); u.number(clip, 64, 8); u.number(clip, 1);
                u.objects.push_back({83, i + 1, clip});
            }
            const Bytes file = u.file(), block = zeros(kBlock);
            Bytes list(16), d;
            put(list, 13, 4, true);
            put(list, file.size(), 4, true); put(list, file.size(), 4, true); put(list, 0, 2, true);
            for (int i = 0; i < 12; ++i) { put(list, kBlock, 4, true); put(list, block.size(), 4, true); put(list, 3, 2, true); }
            put(list, 2, 4, true);
            put(list, 0, 8, true); put(list, file.size(), 8, true); put(list, 4, 4, true); text(list, "CAB-1", true);
            put(list, file.size(), 8, true); put(list, 12 * kBlock, 8, true); put(list, 0, 4, true); text(list, "CAB-1.resource", true);
            text(d, "UnityFS", true); put(d, 6, 4, true); text(d, "5.x.x", true); text(d, "5.6.4p1", true);
            put(d, 0, 8, true); put(d, list.size(), 4, true); put(d, list.size(), 4, true); put(d, 0x40, 4, true);
            add(d, list); add(d, file);
            for (int i = 0; i < 12; ++i) add(d, block);
            folder.write("made.unity3d", d);
            soon({"made.unity3d"}, "a bundle whose sounds lie in one block after the other", [](const Museum::Look& look) { return look.found.empty() && look.unread > 12; });
            Museum::forget();
        }
    }
    // ---- More than there is room for: the first things in the files' order, whichever file is done first.
    {
        Bytes some(16, 1), many(16, 1);
        for (int i = 0; i < 100; ++i) add(some, png);
        const Bytes small = Graphics::encodePng(painted(8, 8, 0));
        for (int i = 0; i < 20000; ++i) add(many, small);
        std::vector<std::string> names{"0.dat"};
        folder.write("0.dat", some);
        for (int i = 1; i < 30; ++i) { names.push_back(std::to_string(i) + ".dat"); folder.write(names.back(), many); }
        const bool areCounted = forget();
        const size_t sofar = mostMemory();
        soon(names, "thirty files with twenty thousand pictures each", [](const Museum::Look& look) {
            return look.found.size() == 20000 && look.found[0].file == "0.dat" && look.found[99].file == "0.dat" && look.found[100].file == "1.dat" && look.found[19999].file == "1.dat" && look.found[100].width == 8;
        });
        check(!areCounted || mostMemory() < sofar + 80, "and what there is no room for isn't kept until the end");
        // A sound that would take two hundred megabytes to be heard, in a file that isn't full: it is no place on the disk.
        Bytes head = wave(0.1, 22050, 9000);
        for (const auto& [at, v] : {std::pair{size_t(4), uint32_t(200u << 20) + 36}, std::pair{size_t(40), uint32_t(200u << 20)}}) for (size_t i = 0; i < 4; ++i) head[at + i] = uint8_t(v >> (8 * i));
        Bytes pack(300, 1);
        add(pack, png); add(pack, head);
        folder.write("made.dat", pack);
        fs::resize_file(folder.path + "/made.dat", pack.size() + (230u << 20));
        soon({"made.dat"}, "a sound of two hundred megabytes", [](const Museum::Look& look) { return look.found.size() == 1 && look.found[0].type == "png"; });
        // Supercell's, as it is before it is packed: it is looked at where it lies.
        Bytes sc{1};
        put(sc, 5 + 32 * 16 * 4); sc.push_back(0); put(sc, 32, 2); put(sc, 16, 2); add(sc, one.rgba);
        sc.push_back(99); put(sc, 200u << 20);
        folder.write("made.sc", sc);
        fs::resize_file(folder.path + "/made.sc", sc.size() + (200u << 20));
        const bool isMeasured = forget();
        const size_t before = mostMemory();
        const auto look = Museum::look(folder.path, {"made.sc"});
        check(look.found.size() == 1 && alike(Museum::picture(folder.path + "/made.sc", look.found[0].piece), one) && (!isMeasured || mostMemory() < before + 48), "a large file that isn't packed isn't taken into memory");
        fs::remove(folder.path + "/made.sc");
        Museum::forget();
    }
    // ---- FMOD's sound banks.
    for (const char version : {'3', '4'}) {
        const std::string name = std::string("sounds") + version + ".fsb";
        keep(name, fsb34(version, {{"first", tone}, {"second", quiet}}));
        const auto look = Museum::look(folder.path, {name});
        check(look.found.size() == 2 && look.found[0].name == "first" && look.found[1].name == "second" && swapsSound(&look.found[0], 9000, quiet, 3000) && swapsSound(&look.found[1], 3000, tone, 9000), "a sound bank: each of its sounds, by name");
    }
    // A sound's file is longer than its samples in the bank, or shorter when there is something between the parts of a song.
    for (const auto& [mode, sound] : {std::pair{1u, tone}, {2u, tone}, {7u, tone}, {11u, [] { Bytes song(44); add(song, mp3(20, 16)); return song; }()}}) {
        const std::string name = "mode" + std::to_string(mode) + ".fsb";
        folder.write(name, fsb5(sound, 5, mode));
        const auto look = Museum::look(folder.path, {name});
        const auto out = [&](size_t most) { return look.found.size() == 1 ? Museum::file(folder.at(look.found[0]), look.found[0].piece, most) : Bytes{}; };
        const size_t size = out(SIZE_MAX).size(), samples = sound.size() - 44;
        check(size && (mode == 11 ? size < samples : size > samples) && out(size).size() == size && out(size - 1).empty() && out(samples).size() == (mode == 11 ? size : 0) && out(0).empty(),
              "what there is room for is measured by the sound's file, and not by its samples");
    }
    {
        keep("other.fsb", fsb5(tone, 5, 15));   // Vorbis without its heads
        const auto look = Museum::look(folder.path, {"other.fsb"});
        check(look.found.empty() && look.unread == 1, "a sound that can't be read is counted");
    }
    // ---- Supercell's file, as it is before it is packed.
    {
        Bytes sc;
        const Bytes pixels = [&] { Bytes out; for (size_t i = 0; i < one.rgba.size(); i += 4) put(out, uint32_t(one.rgba[i] >> 4 << 12 | one.rgba[i + 1] >> 4 << 8 | one.rgba[i + 2] >> 4 << 4 | 15), 2); return out; }();
        sc.push_back(1); put(sc, 5 + pixels.size()); sc.push_back(2); put(sc, 32, 2); put(sc, 16, 2); add(sc, pixels); put(sc, 0, 5);
        keep("ui_tex.sc", sc);
        const auto look = Museum::look(folder.path, {"ui_tex.sc"});
        check(look.found.size() == 1 && look.found[0].isFixed && alike(Museum::picture(folder.at(look.found[0]), look.found[0].piece), one), "a texture of Supercell's");

        // What is on it, in the file beside it: the shapes, with their corners on the screen and on the texture, and what shows them, with its name.
        using Corners = std::vector<std::array<int, 4>>;   // x, y, and where on the texture
        const auto tag = [](Bytes& out, int kind, const Bytes& in) { out.push_back(uint8_t(kind)); put(out, in.size()); add(out, in); };
        const auto shape = [&](int id, const std::vector<Corners>& parts, int kind = 4) {
            Bytes in; put(in, uint32_t(id), 2); put(in, parts.size(), 2);
            if (kind == 22) put(in, 4 * parts.size(), 2);
            for (const auto& part : parts) {
                Bytes one{0};
                if (kind != 4) one.push_back(uint8_t(part.size()));
                for (const auto& c : part) { put(one, uint32_t(c[0])); put(one, uint32_t(c[1])); }
                for (const auto& c : part) { put(one, uint32_t(c[2]), 2); put(one, uint32_t(c[3]), 2); }
                tag(in, kind, one);
            }
            put(in, 0, 5);
            return in;
        };
        const auto clip = [&](int id, const std::vector<int>& children, bool hasSteps) {
            Bytes in; put(in, uint32_t(id), 2); in.push_back(24); put(in, 1, 2);
            if (hasSteps) { put(in, 1); put(in, 0, 6); }
            put(in, children.size(), 2);
            for (const int c : children) put(in, uint32_t(c), 2);
            for (size_t i = 0; i < children.size(); ++i) in.push_back(255);   // names of its parts
            put(in, 0, 5);
            return in;
        };
        const Corners upright{{0, 0, 0, 0}, {160, 0, 8, 0}, {160, 320, 8, 16}, {0, 320, 0, 16}}, clockwise{{0, 0, 24, 0}, {160, 0, 24, 8}, {160, 160, 16, 8}, {0, 160, 16, 0}},
            otherWay{{0, 0, 16, 16}, {160, 0, 16, 8}, {160, 320, 32, 8}, {0, 320, 32, 16}}, outside{{0, 0, 24, 0}, {160, 0, 40, 0}, {160, 320, 40, 16}, {0, 320, 24, 16}}, dot{{0, 0, 3, 3}, {9, 0, 4, 3}, {9, 9, 4, 4}, {0, 9, 3, 4}};
        Bytes about(17);
        const std::vector<std::pair<int, std::string>> names{{10, "hero_run_1"}, {11, "hero_idle"}, {12, "gem"}, {13, "loop"}};
        put(about, names.size(), 2);
        for (const auto& [id, name] : names) put(about, uint32_t(id), 2);
        for (const auto& [id, name] : names) { about.push_back(uint8_t(name.size())); text(about, name); }
        tag(about, 2, shape(1, {upright, outside, dot}));
        tag(about, 2, shape(2, {clockwise, {{0, 0, 8, 8}, {80, 0, 16, 8}, {80, 80, 16, 16}, {0, 80, 8, 16}}}));
        // Of the whole texture: 65535 is its edge.
        Corners part = otherWay; for (auto& c : part) { c[2] = c[2] * 65535 / 32; c[3] = c[3] * 65535 / 16; }
        tag(about, 18, shape(3, {part}, 22));
        tag(about, 3, clip(10, {1, 14}, false)); tag(about, 12, clip(11, {1}, true)); tag(about, 12, clip(12, {2}, true)); tag(about, 12, clip(13, {13}, true)); tag(about, 3, clip(14, {3}, false));
        put(about, 0, 5);
        keep("ui.sc", about);
        const auto both = Museum::look(folder.path, {"ui.sc", "ui_tex.sc"});
        const auto figures = both.found.size() == 1 ? both.found[0].figures : std::vector<Museum::Figure>{};
        const auto is = [&](const std::string& name, Graphics::ArtPlace p) { return std::any_of(figures.begin(), figures.end(), [&](const auto& f) { return f.name == name && f.place.x == p.x && f.place.y == p.y && f.place.w == p.w && f.place.h == p.h && f.place.turn == p.turn; }); };
        check(figures.size() == 4 && is("hero", {0, 0, 8, 16, 0}), "a figure of Supercell's, with what all its names have in common");
        check(is("gem_1", {16, 0, 8, 8, 1}) && is("gem_2", {8, 8, 8, 8, 0}), "one that lies on its side, and a second one of that name");
        check(is("hero_run_1", {16, 8, 16, 8, -1}), "and on the other one, shown by a part of something");
        // All in one file, and one that is cut off somewhere.
        Bytes whole(about.begin(), about.end() - 5); add(whole, sc);
        keep("all.sc", whole);
        check(Museum::look(folder.path, {"all.sc"}).found.size() == 1 && Museum::look(folder.path, {"all.sc"}).found[0].figures.size() == 4, "in one file with the texture");
        for (size_t n = 0; n < about.size(); n += 3) { folder.write("ui.sc", Bytes(about.begin(), about.begin() + std::ptrdiff_t(n))); Museum::look(folder.path, {"ui_tex.sc"}); }
        // What a texture's own file says counts when the one beside it can't be read, or says nothing.
        folder.write("own_tex.sc", whole);
        Bytes broken{'S', 'C'}; put(broken, 1, 4, true); put(broken, 16, 4, true); broken.resize(300, 0x5A);
        for (const Bytes& other : {broken, Bytes(19)}) {
            folder.write("own.sc", other);
            const auto own = Museum::look(folder.path, {"own_tex.sc"});
            check(own.found.size() == 1 && own.found[0].figures.size() == 4 && own.found[0].figures[0].name.starts_with("hero"), "its figures are the ones in its own file then");
        }
        folder.write("own.sc", about);
        check(Museum::look(folder.path, {"own_tex.sc"}).found[0].figures.size() == 4, "and else those of the other one");
        // More figures than there is room for: those that stay have their names, each its own.
        {
            constexpr int kSide = 512;
            Bytes texture;
            texture.push_back(1); put(texture, 5 + kSide * kSide); texture.push_back(10); put(texture, kSide, 2); put(texture, kSide, 2); texture.resize(texture.size() + kSide * kSide, 0x7F); put(texture, 0, 5);
            const auto at = [](int i) { const int x = i % 400, y = i / 400; return Corners{{0, 0, x, y}, {160, 0, x + 8, y}, {160, 160, x + 8, y + 8}, {0, 160, x, y + 8}}; };
            std::vector<Corners> first, second;
            for (int i = 0; i < 60000; ++i) { first.push_back(at(i)); second.push_back(at(i + 60000)); }
            Bytes sheet(17);
            put(sheet, 1, 2); put(sheet, 10, 2); sheet.push_back(4); text(sheet, "hero");
            tag(sheet, 2, shape(1, first)); tag(sheet, 2, shape(2, second)); tag(sheet, 3, clip(10, {2}, false)); put(sheet, 0, 5);
            for (const char* name : {"many", "more"}) { folder.write(name + std::string("_tex.sc"), texture); folder.write(name + std::string(".sc"), sheet); }
            const auto look = Museum::look(folder.path, {"many_tex.sc", "more_tex.sc"});
            const auto& on = look.found.at(0).figures;
            check(on.size() == 100000 && on[0].name == "many_1" && on[59999].name == "many_60000" && on[60000].name == "hero_1" && on[99999].name == "hero_40000", "a hundred thousand figures and no more, each with its name");
            check(look.found.size() == 2 && look.found[1].file == "more_tex.sc" && look.found[1].figures.empty(), "the next file's textures are found all the same");
        }
        // Figures on a texture that isn't there take no room from those that are.
        {
            Bytes texture;
            texture.push_back(1); put(texture, 5); texture.push_back(10); put(texture, 512, 2); put(texture, 512, 2);
            texture.push_back(1); put(texture, 5 + 64 * 64); texture.push_back(10); put(texture, 64, 2); put(texture, 64, 2); texture.resize(texture.size() + 64 * 64, 0x7F); put(texture, 0, 5);
            const auto at = [](int i) { const int x = i % 400, y = i / 400; return Corners{{0, 0, x, y}, {160, 0, x + 8, y}, {160, 160, x + 8, y + 8}, {0, 160, x, y + 8}}; };
            std::vector<Corners> gone;
            for (int i = 0; i < 60000; ++i) gone.push_back(at(i));
            Bytes own = shape(3, {upright});
            own[4 + 5] = 1;   // which texture it lies on: the second one
            Bytes sheet(17);
            put(sheet, 1, 2); put(sheet, 10, 2); sheet.push_back(4); text(sheet, "hero");
            tag(sheet, 2, shape(1, gone));
            for (auto& corners : gone) for (auto& c : corners) c[3] += 150;
            tag(sheet, 2, shape(2, gone)); tag(sheet, 2, own); tag(sheet, 3, clip(10, {3}, false)); put(sheet, 0, 5);
            Bytes both(sheet.begin(), sheet.end() - 5); add(both, texture);
            folder.write("half_tex.sc", texture); folder.write("half.sc", sheet); folder.write("one.sc", both);
            for (const char* name : {"half_tex.sc", "one.sc"}) {
                const auto look = Museum::look(folder.path, {name});
                check(look.found.size() == 1 && look.found[0].width == 64 && look.found[0].figures.size() == 1 && look.found[0].figures[0].name == "hero", "a hundred thousand figures on a texture that isn't there take no room from the one that has its own");
            }
        }
        // Very many names for one that shows very much: over in a moment.
        {
            Bytes many(17);
            constexpr int kNames = 30000;
            put(many, kNames, 2);
            for (int i = 0; i < kNames; ++i) put(many, 10, 2);
            for (int i = 0; i < kNames; ++i) { many.push_back(2); text(many, "ab"); }
            tag(many, 2, shape(1, {upright}));
            std::vector<int> all(60000);
            for (size_t i = 0; i < all.size(); ++i) all[i] = int(i < 30000 ? i + 100 : 1);
            for (int i = 100; i < 30100; ++i) tag(many, 2, shape(i, {}));
            tag(many, 3, clip(10, all, false));
            put(many, 0, 5);
            folder.write("ui.sc", many);
            const auto start = std::chrono::steady_clock::now();
            const auto it = Museum::look(folder.path, {"ui.sc", "ui_tex.sc"});
            check(it.found.size() == 1 && it.found[0].figures.size() == 1 && it.found[0].figures[0].name == "ab" && std::chrono::steady_clock::now() - start < std::chrono::seconds(4), "thirty thousand names for one thing");
            // One shape again and again: the last one counts, once.
            many.assign(19, 0);
            for (int i = 0; i < 30000; ++i) tag(many, 2, shape(1, i < 29999 ? std::vector<Corners>{} : std::vector<Corners>(30000, upright)));
            put(many, 0, 5);
            folder.write("ui.sc", many);
            soon({"ui.sc"}, "thirty thousand shapes with one number", [](const Museum::Look& look) { return look.found.empty(); });
            folder.write("ui.sc", many);
            keep("ui_tex.sc", sc);
            soon({"ui.sc", "ui_tex.sc"}, "and with their texture", [](const Museum::Look& look) { return look.found.size() == 1 && look.found[0].figures.size() == 1; });
            keep("ui_tex.sc", sc);
            Bytes head{'S', 'C'}; put(head, 4, 4, true); put(head, 64, 4, true); head.resize(64);
            folder.write("ui.sc", head);
            check(Museum::look(folder.path, {"ui.sc"}).found.empty(), "a head that is longer than its file");
        }
        for (size_t i = 17; i < about.size(); ++i) { Bytes odd = about; odd[i] ^= 0xFF; folder.write("ui.sc", odd); Museum::look(folder.path, {"ui_tex.sc"}); }
        check(true, "nonsense in it stops nothing");
    }
    // ---- The packings themselves.
    {
        const std::string words = [] { std::string s; for (int i = 0; i < 8; ++i) s += "the same words again and again, "; return s; }();
        const Bytes properties{93, 0, 0, 1, 0}, in{0, 58, 26, 8, 206, 118, 217, 118, 211, 147, 206, 224, 108, 92, 117, 228, 6, 10, 13, 246, 17, 233, 135, 246, 86, 128, 243, 63, 82, 186, 184, 201, 223, 113, 110, 31, 255, 202, 175, 112, 0};
        Bytes out;
        check(Museum::unpackLzma(properties, in, words.size(), out) && std::string(out.begin(), out.end()) == words, "LZMA");
        check(!Museum::unpackLzma(properties, std::span(in).first(20), words.size(), out), "and not from half of it");
        check(!Museum::unpackLzma(properties, Bytes{0}, 1, out) && !Museum::unpackLzma(properties, std::span(in).first(4), 1, out), "nor from next to nothing");
        const Bytes repeats{0x4F, 'a', 'b', 'c', 'd', 4, 0, 1, 0x50, 'v', 'w', 'x', 'y', 'z'};   // four, 20 more from four back, five at the end
        check(Museum::unpackLz4(repeats, 29, out) && std::string(out.begin(), out.end()) == "abcdabcdabcdabcdabcdabcdvwxyz", "LZ4");
        check(!Museum::unpackLz4(Bytes{0x4F, 'a', 'b', 'c', 'd', 9, 0, 1, 0x50, 'v', 'w', 'x', 'y', 'z'}, 29, out) && !Museum::unpackLz4(repeats, 28, out), "and nothing from before its start or past its end");
    }
    // ---- Quake / Half-Life / Xash3D PACK (.pak) archives.
    {
        Bytes pak;
        text(pak, "PACK");
        const uint32_t dataOff = 12;
        const uint32_t pngOff = dataOff, pngSize = uint32_t(png.size());
        const uint32_t wavOff = pngOff + pngSize, wavSize = uint32_t(quiet.size());
        const uint32_t dirOff = wavOff + wavSize, dirSize = 2 * 64;
        put(pak, dirOff); put(pak, dirSize);
        add(pak, png); add(pak, quiet);
        auto addPakEnt = [&](const std::string& name, uint32_t off, uint32_t sz) {
            Bytes ent(64, 0);
            std::memcpy(ent.data(), name.data(), std::min<size_t>(name.size(), 55));
            for (int i = 0; i < 4; ++i) { ent[56 + i] = uint8_t(off >> (8 * i)); ent[60 + i] = uint8_t(sz >> (8 * i)); }
            add(pak, ent);
        };
        addPakEnt("gfx/title.png", pngOff, pngSize);
        addPakEnt("sound/boom.wav", wavOff, wavSize);
        folder.write("extras.pak", pak);
        const auto look = Museum::look(folder.path, {"extras.pak"});
        check(look.found.size() == 2 && look.found[0].name == "gfx/title.png" && look.found[0].kind == Found::Kind::Picture &&
              look.found[1].name == "sound/boom.wav" && look.found[1].kind == Found::Kind::Sound, "Quake PACK (.pak) archive");
        check(alike(Museum::picture(folder.at(look.found[0]), look.found[0].piece), one), "picture from .pak");
        check(!Museum::file(folder.at(look.found[1]), look.found[1].piece).empty(), "sound from .pak");
    }
    // ---- What is no piece at all.
    check(!Museum::picture(folder.path + "/data.pak", "") && !Museum::picture(folder.path + "/data.pak", "-p1.99999.99999.0@0+9") && Museum::file(folder.path + "/data.pak", "-f0.0.0.0@999999999+50").empty() &&
          Museum::file(folder.path + "/gone", "-f0.0.0.0@0+50").empty() && Museum::put(folder.path + "/data.pak", "-f0.0.0.0@5+", one).empty(), "a place that isn't there gives nothing");
    // ---- Damaged copies of all of them: nothing breaks, and no change goes past the end of its file.
    {
        std::mt19937 r(3);
        bool inside = true;
        size_t finds = 0;
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        for (size_t run = 0; run < 1200 && (run < 200 || std::chrono::steady_clock::now() < end); ++run) {
            const auto& [name, whole] = made[run % made.size()];
            Bytes d = whole;
            for (int i = int(r() % 4) + 1; i; --i) { const size_t at = r() % (r() % 3 ? std::min<size_t>(d.size(), 900) : d.size()); if (r() % 12 == 0) d.resize(at + 1); else d[at] = r() % 3 ? uint8_t(r()) : 0xFF; }
            folder.write(name, d);
            const auto look = Museum::look(folder.path, {name});
            finds += look.found.size();
            for (const Found& f : look.found) {
                const uint64_t size = fs::file_size(folder.at(f));
                for (const auto& p : Museum::asItIs(folder.at(f), f.piece)) inside = inside && p.at <= size && p.bytes.size() <= size - p.at;
                const auto patches = f.kind == Found::Kind::Sound ? Museum::put(folder.at(f), f.piece, std::span<const uint8_t>(quiet)) : Museum::put(folder.at(f), f.piece, one);
                for (const auto& p : patches) inside = inside && p.at <= size && p.bytes.size() <= size - p.at;
            }
        }
        check(inside && finds > 100, "damaged files do no harm");
    }
    return 0;
}
