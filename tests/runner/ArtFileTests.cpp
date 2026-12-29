// A game's picture and sound files, read, changed and written again (runtime/graphics/ArtFile.hpp and
// runtime/audio/SoundFile.hpp): the game museum, the mod workshop and "Remix". The files are made here from the formats' descriptions, not with the code under test.
#include "runtime/audio/SoundFile.hpp"
#include "runtime/graphics/ArtFile.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <zlib.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

using namespace Hydrogen::Graphics;

namespace {

using Bytes = std::vector<uint8_t>;
using Rgba = std::array<int, 4>;

void le(Bytes& out, uint32_t v, int bytes = 4) { for (int i = 0; i < bytes; ++i) out.push_back(uint8_t(v >> (8 * i))); }
Bytes pvr2(int w, int h, uint32_t flags, const Bytes& data, uint32_t smaller = 0, uint32_t alphaMask = 0) {
    Bytes out;
    for (uint32_t v : {52u, uint32_t(h), uint32_t(w), smaller, flags, uint32_t(data.size()), 0u, 0u, 0u, 0u, alphaMask, 0x21525650u, 1u}) le(out, v);
    out.insert(out.end(), data.begin(), data.end());
    return out;
}
Bytes pvr3(int w, int h, const char* names, uint32_t bits, const Bytes& data, uint32_t flags = 0, uint32_t more = 0) {
    Bytes out;
    le(out, 0x03525650); le(out, flags);
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(names[i]));
    for (uint32_t v : {bits, 0u, 0u, uint32_t(h), uint32_t(w), 1u, 1u, 1u, 1u, more}) le(out, v);
    out.insert(out.end(), std::min(more, 64u), 0xEE);
    out.insert(out.end(), data.begin(), data.end());
    return out;
}
Rgba at(const Image& p, int x, int y) {
    const uint8_t* c = &p.rgba[size_t(y * p.width + x) * 4];
    return {c[0], c[1], c[2], c[3]};
}
bool near(Rgba a, Rgba b, int by = 1) {
    for (size_t i = 0; i < 4; ++i) if (std::abs(a[i] - b[i]) > by) return false;
    return true;
}
Image filled(int w, int h, const std::function<Rgba(int, int)>& colour) {
    Image p;
    p.width = w; p.height = h;
    p.opaque = true;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const Rgba c = colour(x, y);
        for (int v : c) p.rgba.push_back(uint8_t(v));
        p.opaque = p.opaque && c[3] == 255;
    }
    return p;
}
ImagePtr read(const Bytes& b) { return decodeArt(b.data(), b.size()); }
bool same(const Image& a, const Image& b, int by = 1) {
    if (a.width != b.width || a.height != b.height) return false;
    for (size_t i = 0; i < a.rgba.size(); ++i) if (std::abs(int(a.rgba[i]) - int(b.rgba[i])) > by) return false;
    return true;
}
Bytes gzip(const Bytes& in, int window) {
    z_stream z{};
    deflateInit2(&z, 6, Z_DEFLATED, window, 8, Z_DEFAULT_STRATEGY);
    Bytes out(in.size() + 200);
    z.next_in = const_cast<Bytef*>(in.data()); z.avail_in = uInt(in.size());
    z.next_out = out.data(); z.avail_out = uInt(out.size());
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

} // namespace

int runArtFileTests(const std::function<void(bool, const char*)>& check) {
    // ---- Plain colours. One pixel each: red, green, blue, and half see-through white.
    {
        Bytes d;
        for (uint32_t v : {0xF00Fu, 0x0F0Fu, 0x00FFu, 0xFFF8u}) le(d, v, 2);
        const Bytes file = pvr2(2, 2, 0x8010, d);
        const auto p = read(file);
        check(p && p->width == 2 && p->height == 2 && !p->opaque && near(at(*p, 0, 0), {255, 0, 0, 255}) && near(at(*p, 1, 0), {0, 255, 0, 255}) &&
              near(at(*p, 0, 1), {0, 0, 255, 255}) && near(at(*p, 1, 1), {136, 136, 136, 136}), "a PVR file with 4 bits a colour is read, and holds what is see-through");
        check(p && encodeLike(file.data(), file.size(), *p) == file, "written again unchanged, it is the same file");
        Image other = filled(2, 2, [](int x, int y) { return x == y ? Rgba{0, 0, 255, 255} : Rgba{0, 0, 0, 0}; });
        const Bytes made = encodeLike(file.data(), file.size(), other);
        const auto back = read(made);
        check(made.size() == file.size() && !std::memcmp(made.data(), file.data(), 52) && back && same(*back, other), "another picture in it: the same kind of file, as large as before");
        check(encodeLike(file.data(), file.size(), filled(4, 2, [](int, int) { return Rgba{1, 1, 1, 255}; })).empty(), "a picture of another size is not written");
    }
    {
        Bytes d;
        le(d, 0xF800, 2); le(d, 0x07E0, 2); le(d, 0x001F, 2); le(d, 0xFFFF, 2);
        const auto p = read(pvr2(2, 2, 0x13, d));
        check(p && p->opaque && near(at(*p, 0, 0), {255, 0, 0, 255}) && near(at(*p, 1, 0), {0, 255, 0, 255}) && near(at(*p, 0, 1), {0, 0, 255, 255}), "5, 6 and 5 bits a colour");
        Bytes s;
        le(s, 0xF801, 2); le(s, 0x07C0, 2);
        const auto q = read(pvr2(2, 1, 0x8011, s));
        check(q && near(at(*q, 0, 0), {255, 0, 0, 255}) && at(*q, 1, 0)[3] == 0, "5 bits a colour and one for see-through");
        const auto grey = read(pvr2(2, 1, 0x16, {10, 200}));
        check(grey && grey->width == 2 && grey->height == 1 && near(at(*grey, 0, 0), {10, 10, 10, 255}) && near(at(*grey, 1, 0), {200, 200, 200, 255}), "greys");
        const Bytes greys = pvr2(1, 1, 0x16, {0}), made = encodeLike(greys.data(), greys.size(), filled(1, 1, [](int, int) { return Rgba{0, 255, 0, 255}; }));
        check(made.size() == 53 && std::abs(int(made[52]) - 150) < 2, "a coloured picture in the place of a grey one is as bright as it was");
        check(!read(pvr2(2, 2, 0x13, {0, 0, 0})) && !read(pvr2(5000, 1, 0x16, Bytes(5000))) && read(pvr2(4096, 1, 0x16, Bytes(4096))), "a file with less in it than it says, or a picture larger than any game's, is refused");
        const auto bgra = read(pvr2(1, 1, 0x801A, {1, 2, 3, 255}));
        check(bgra && at(*bgra, 0, 0) == Rgba{3, 2, 1, 255}, "blue before red");
        const Bytes three = pvr2(1, 1, 0x15, {9, 8, 7});
        const auto t = read(three);
        check(t && at(*t, 0, 0) == Rgba{9, 8, 7, 255} && encodeLike(three.data(), three.size(), *t) == three, "three bytes a pixel");
    }
    // ---- Version 3, with something of the maker's between the header and the picture; colours already times their alpha.
    {
        const Bytes file = pvr3(1, 2, "rgba", 0x08080808, {100, 50, 0, 200, 0, 0, 0, 0}, 0, 12);
        const auto p = read(file);
        check(p && p->width == 1 && p->height == 2 && near(at(*p, 0, 0), {78, 39, 0, 200}), "a PVR file of version 3");
        check(p && read(encodeLike(file.data(), file.size(), *p)) && same(*read(encodeLike(file.data(), file.size(), *p)), *p), "and back");
        const Bytes times = pvr3(1, 1, "rgba", 0x08080808, {100, 50, 0, 200}, 2);
        const auto q = read(times);
        check(q && at(*q, 0, 0) == Rgba{100, 50, 0, 200} && encodeLike(times.data(), times.size(), *q) == times, "colours that are already times their alpha stay so");
        check(!read(pvr3(1, 1, "rgba", 0x08080808, {1, 2, 3, 4}, 0, 0x7FFFFFFF)) && !read(pvr3(1, 1, "dept", 0x20, {1, 2, 3, 4})), "a header that lies, or an unknown kind, is refused");
    }
    // ---- Smaller versions behind the picture get the new picture too.
    {
        Bytes d;
        for (int i = 0; i < 16 + 4 + 1; ++i) le(d, 0xF800, 2);
        const Bytes file = pvr2(4, 4, 0x113, d, 2);
        const Bytes made = encodeLike(file.data(), file.size(), filled(4, 4, [](int, int) { return Rgba{0, 0, 255, 255}; }));
        bool blue = made.size() == file.size();
        for (size_t i = 52; blue && i < made.size(); i += 2) blue = made[i] == 0x1F && made[i + 1] == 0;
        check(blue, "a texture's smaller versions are made from the new picture");
        Bytes newer = pvr3(2, 2, "rgba", 0x08080808, Bytes(20, 255));
        newer[44] = 2;
        const Bytes dark = encodeLike(newer.data(), newer.size(), filled(2, 2, [](int, int) { return Rgba{0, 0, 0, 255}; }));
        check(dark.size() == newer.size() && dark[68] == 0 && dark[71] == 255, "in files of version 3 too");
        // 8 x 4, then 4 x 2, 2 x 1 and 1 x 1: the last one has another shape than the picture.
        const Bytes wide = pvr2(8, 4, 0x115, Bytes((32 + 8 + 2 + 1) * 3, 255), 3);
        const Bytes sides = encodeLike(wide.data(), wide.size(), filled(8, 4, [](int x, int) { return x < 4 ? Rgba{0, 0, 0, 255} : Rgba{200, 0, 0, 255}; }));
        const auto red = [&](size_t pixel) { return sides.size() == wide.size() ? int(sides[52 + pixel * 3]) : -1; };
        check(red(32) == 0 && red(35) == 200 && red(40) <= 25 && red(41) >= 175 && red(42) > 60 && red(42) < 140, "every version of a wide texture is made from the new picture");
        const Bytes cut(file.begin(), file.end() - 4);
        check(encodeLike(cut.data(), cut.size(), filled(4, 4, [](int, int) { return Rgba{0, 0, 255, 255}; })).size() == cut.size(), "missing smaller versions are no harm");
    }
    // ---- The sides of a cube, or a stack of pictures, in one file: only the first would be a new one.
    {
        const Image one = filled(1, 1, [](int, int) { return Rgba{1, 2, 3, 255}; });
        bool seen = true, written = false;
        const auto tried = [&](const Bytes& file) { seen = seen && read(file); written = written || !encodeLike(file.data(), file.size(), one).empty(); };
        for (size_t field : {32u, 36u, 40u}) { Bytes file = pvr3(1, 1, "rgba", 0x08080808, Bytes(24, 255)); file[field] = 6; tried(file); }
        tried(pvr2(1, 1, 0x1012, Bytes(24, 255)));
        tried(pvr2(1, 1, 0x4012, Bytes(24, 255)));
        Bytes six = pvr2(1, 1, 0x12, Bytes(24, 255));
        six[48] = 6;
        tried(six);
        check(seen && !written, "a texture of several pictures can be looked at, and isn't half changed");
    }
    // ---- What a file says about its size is believed before anything is unpacked.
    {
        int asked = 0;
        setPlatformImageDecoder([&asked](const uint8_t*, size_t) { ++asked; auto p = std::make_shared<Image>(); p->width = p->height = 1; p->rgba.assign(4, 255); return p; });
        const auto be = [](Bytes& b, uint32_t v, int bytes = 4) { for (int i = bytes - 1; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i))); };
        const auto text = [](const char* t) { return Bytes(t, t + std::strlen(t)); };
        const auto jpeg = [&](uint32_t w, uint32_t h) {
            Bytes b{0xFF, 0xD8, 0xFF, 0xE1, 0, 6, 0xFF, 0xC0, 9, 9, 0xFF, 0xFF, 0xC2, 0, 11, 8};   // a preview's header inside another piece doesn't count
            be(b, h, 2); be(b, w, 2);
            b.insert(b.end(), {1, 1, 0x11, 0});
            return b;
        };
        const auto gif = [&](uint32_t w, uint32_t h) { Bytes b = text("GIF89a"); le(b, w, 2); le(b, h, 2); b.resize(40); return b; };
        const auto bmp = [&](int w, int h) { Bytes b = text("BM"); b.resize(14); le(b, 40); le(b, uint32_t(w)); le(b, uint32_t(h)); b.resize(60); return b; };
        const auto webp = [&](const char* kind, uint32_t w, uint32_t h) {
            Bytes b = text("RIFF....WEBP");
            const Bytes k = text(kind);
            b.insert(b.end(), k.begin(), k.end()); le(b, 10);
            if (k[3] == 'X') { le(b, 0); le(b, w - 1, 3); le(b, h - 1, 3); }
            else if (k[3] == 'L') { b.push_back(0x2F); le(b, (w - 1) | (h - 1) << 14); }
            else { b.insert(b.end(), {0, 0, 0, 0x9D, 1, 0x2A}); le(b, w, 2); le(b, h, 2); }
            b.resize(40);
            return b;
        };
        for (const Bytes& b : {jpeg(4096, 16), gif(16, 4096), bmp(4096, -16), webp("VP8X", 4096, 16), webp("VP8L", 16, 4096), webp("VP8 ", 4096, 16)}) read(b);
        check(asked == 6, "a picture as large as a game's can be is unpacked, of every kind");
        asked = 0;
        for (const Bytes& b : {jpeg(4097, 16), jpeg(16, 65535), gif(16, 4097), bmp(16, -4097), bmp(1 << 29, 16), webp("VP8X", 16777216, 16), webp("VP8L", 16, 4097), webp("VP8 ", 16383, 16), text("II*.........................")}) read(b);
        check(asked == 0, "a larger one, or one that says nothing, isn't even started on");
        // A PNG of a few hundred bytes that would need 2 GB, also behind a first header that is modest.
        Bytes png = encodePng(filled(2, 2, [](int, int) { return Rgba{1, 2, 3, 255}; }));
        check(read(png) != nullptr, "a small PNG");
        Bytes twice = png;
        Bytes head(png.begin() + 8, png.begin() + 33);
        for (size_t i : {8u, 12u}) { head[i] = 0; head[i + 1] = 0; head[i + 2] = 0x40; head[i + 3] = 0; }
        twice.insert(twice.begin() + 33, head.begin(), head.end());
        std::copy(head.begin(), head.end(), png.begin() + 8);
        asked = 0;
        check(!read(png) && !read(twice) && asked == 0, "a PNG that says it is 16384 x 16384 isn't unpacked");
        // What comes after the end is no part of it, whatever it looks like.
        Bytes longer = encodePng(filled(2, 2, [](int, int) { return Rgba{1, 2, 3, 255}; }));
        longer.insert(longer.end(), head.begin(), head.end());
        check(read(longer) != nullptr, "but a header after a PNG's end says nothing about it");
        setPlatformImageDecoder({});
    }
    // ---- And neither is more unpacked than the size asks for, nor room made for what the file can't hold. A PNG by hand,
    // every pixel its own place, whole or in the seven passes of an interlaced one, and with zeros after the picture.
    {
        const auto made = [](uint32_t w, uint32_t h, bool passes, size_t more, uint32_t saysW = 0) {
            const auto be = [](Bytes& b, uint32_t v) { for (int i = 3; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i))); };
            Bytes rows, file{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'}, head;
            const auto pass = [&](uint32_t x0, uint32_t y0, uint32_t dx, uint32_t dy) {
                for (uint32_t y = y0; y < h && x0 < w; y += dy) {
                    rows.push_back(0);
                    for (uint32_t x = x0; x < w; x += dx) rows.insert(rows.end(), {uint8_t(x), uint8_t(y), 7, 255});
                }
            };
            if (!passes) pass(0, 0, 1, 1);
            else { pass(0, 0, 8, 8); pass(4, 0, 8, 8); pass(0, 4, 4, 8); pass(2, 0, 4, 4); pass(0, 2, 2, 4); pass(1, 0, 2, 2); pass(0, 1, 1, 2); }
            Bytes packed(1 << 20);
            z_stream z{};
            deflateInit(&z, 1);
            z.next_out = packed.data(); z.avail_out = uInt(packed.size());
            z.next_in = rows.data(); z.avail_in = uInt(rows.size());
            deflate(&z, Z_NO_FLUSH);
            Bytes zeros(1 << 20);
            for (; more; more -= zeros.size()) { z.next_in = zeros.data(); z.avail_in = uInt(zeros.size()); deflate(&z, Z_NO_FLUSH); }
            const bool ended = deflate(&z, Z_FINISH) == Z_STREAM_END;
            packed.resize(ended ? packed.size() - z.avail_out : 0);
            deflateEnd(&z);
            const auto chunk = [&](const char* type, const Bytes& body) {
                be(file, uint32_t(body.size()));
                file.insert(file.end(), type, type + 4);
                file.insert(file.end(), body.begin(), body.end());
                be(file, 0);
            };
            be(head, saysW ? saysW : w); be(head, saysW ? saysW : h);
            head.insert(head.end(), {8, 6, 0, 0, uint8_t(passes)});
            chunk("IHDR", head); chunk("IDAT", packed); chunk("IEND", {});
            return file;
        };
        const auto right = [](const ImagePtr& p, int w, int h) {
            bool all = p && p->width == w && p->height == h;
            for (int y = 0; all && y < h; ++y) for (int x = 0; x < w; ++x) all = all && at(*p, x, y) == Rgba{x, y, 7, 255};
            return all;
        };
        bool all = true;
        for (uint32_t w = 1; w <= 9; ++w) for (uint32_t h = 1; h <= 9; ++h) for (const bool passes : {false, true}) {
            const Bytes file = made(w, h, passes, 0);
            all = all && right(decodePng(file.data(), file.size()), int(w), int(h));
        }
        check(all, "PNGs of every small size, interlaced or not");
        // The most memory at one time since it was last asked, in KB. Linux keeps the books.
        const auto most = [](bool startOver) -> long {
#ifdef __GLIBC__
            if (startOver) ::malloc_trim(0);   // what earlier checks let go would be taken again unseen
#endif
            if (startOver) { FILE* f = std::fopen("/proc/self/clear_refs", "w"); if (!f) return -1; std::fputs("5", f); if (std::fclose(f)) return -1; }
            long kb = -1;
            char line[128];
            if (FILE* f = std::fopen("/proc/self/status", "r")) { while (std::fgets(line, sizeof line, f)) if (std::sscanf(line, "VmHWM: %ld", &kb) == 1) break; std::fclose(f); }
            return kb;
        };
        const auto costs = [&](const Bytes& file, ImagePtr& p) { const long before = most(true); p = decodePng(file.data(), file.size()); return before < 0 ? 0 : most(false) - before; };
#ifdef __linux__
        // Or the next ones would be right wherever nothing is measured.
        const long none = most(true);
        {
            Bytes much(size_t(48) << 20);
            for (size_t i = 0; i < much.size(); i += 4096) const_cast<volatile uint8_t&>(much[i]) = 1;   // or the compiler leaves them out
            check(none > 0 && most(false) - none > 40 << 10, "48 MB show when they are taken, so the next checks do measure");
        }
#endif
        ImagePtr p;
        for (const bool passes : {false, true}) {
            const long kb = costs(made(3, 2, passes, size_t(128) << 20), p);
            check(right(p, 3, 2) && kb < 16 << 10, passes ? "nor for an interlaced one" : "a small PNG with 128 MB behind its picture takes no memory for them");
        }
        const long kb = costs(made(3, 2, false, 0, 16384), p);
        check(!p && kb < 16 << 10, "nor does one that says it is 16384 x 16384 and has six pixels");
        // Large enough to hold that much, and then it is nothing that can be unpacked.
        for (const bool passes : {false, true}) {
            Bytes empty = made(3, 2, passes, 0, 16384);
            empty.resize(33);
            empty.insert(empty.end(), {0, 0x20, 0, 0, 'I', 'D', 'A', 'T'});
            empty.resize(empty.size() + (2 << 20) + 4);
            const long none = costs(empty, p);
            check(!p && none < 16 << 10, passes ? "nor an interlaced one" : "nor one with two megabytes of nothing");
        }
    }
    // ---- Compressed textures, read and written.
    {
        // A block of ETC1 with both halves the same grey: base 4 bits a colour (8, 8, 8), smallest steps.
        const Bytes block{0x88, 0x88, 0x88, 0x00, 0, 0, 0, 0};
        const auto p = read(pvr2(4, 4, 0x36, block));
        check(p && p->width == 4 && near(at(*p, 0, 0), {138, 138, 138, 255}, 4), "ETC1 in a PVR file");
        Bytes pkm{'P', 'K', 'M', ' ', '1', '0', 0, 0, 0, 4, 0, 4, 0, 3, 0, 2};
        pkm.insert(pkm.end(), block.begin(), block.end());
        const auto q = read(pkm);
        check(q && q->width == 3 && q->height == 2, "a PKM file, as large as the picture and not as its blocks");
        const Image red = filled(3, 2, [](int, int) { return Rgba{255, 0, 0, 255}; });
        const Bytes reds = encodeLike(pkm.data(), pkm.size(), red);
        check(reds.size() == pkm.size() && !std::memcmp(reds.data(), pkm.data(), 16) && read(reds) && same(*read(reds), red, 8), "and another picture in it");
        Bytes tc;
        for (int i = 0; i < 4; ++i) { le(tc, 0); le(tc, 0xFFFFFFFE); }   // PVRTC, 8 x 8: both colours white, solid
        const auto r = read(pvr2(8, 8, 0x19, tc));
        check(r && r->width == 8 && near(at(*r, 3, 3), {255, 255, 255, 255}, 8), "PVRTC in a PVR file");
        const auto clear = read(pvr2(8, 8, 0x8019, Bytes(32))), solid = read(pvr2(8, 8, 0x19, Bytes(32)));
        check(clear && !clear->opaque && at(*clear, 3, 3)[3] == 0 && solid && solid->opaque, "with holes, if the file says that it may have some");
    }
    // ---- The other files that textures come in.
    {
        const auto colour = [](int x, int y) { return Rgba{x * 60, y * 120, (x + y) % 2 * 255, 255}; };
        const Image was = filled(4, 2, colour), next = filled(4, 2, [&](int x, int y) { return colour(3 - x, 1 - y); });
        const auto rows = [&](std::initializer_list<int> order, bool fromBelow) {
            Bytes d;
            for (int y = 0; y < 2; ++y) for (int x = 0; x < 4; ++x) for (const int c : order) d.push_back(uint8_t(colour(x, fromBelow ? 1 - y : y)[size_t(c)]));
            return d;
        };
        const auto works = [&](const Bytes& file) {
            const auto p = read(file);
            const Bytes other = encodeLike(file.data(), file.size(), next);
            return p && same(*p, was) && encodeLike(file.data(), file.size(), *p) == file && other.size() == file.size() && read(other) && same(*read(other), next);
        };
        Bytes ktx{0xAB, 'K', 'T', 'X', ' ', '1', '1', 0xBB, '\r', '\n', 0x1A, '\n'};
        for (const uint32_t v : {0x04030201u, 0x1401u, 1u, 0x1908u, 0x8058u, 0x1908u, 4u, 2u, 0u, 0u, 1u, 1u, 0u, 32u}) le(ktx, v);
        const Bytes rgba = rows({0, 1, 2, 3}, false), bgra = rows({2, 1, 0, 3}, false);
        ktx.insert(ktx.end(), rgba.begin(), rgba.end());
        check(works(ktx), "a KTX file");
        Bytes dds{'D', 'D', 'S', ' '};
        for (const uint32_t v : {124u, 0x100Fu, 2u, 4u, 16u, 0u, 1u}) le(dds, v);
        dds.resize(76);
        for (const uint32_t v : {32u, 0x41u, 0u, 32u, 0xFF0000u, 0xFF00u, 0xFFu, 0xFF000000u, 0x1000u}) le(dds, v);
        dds.resize(128);
        dds.insert(dds.end(), bgra.begin(), bgra.end());
        check(works(dds), "a DDS file");
        const auto tga = [&](int kind, bool fromBelow, const Bytes& data) {
            Bytes out{0, 0, uint8_t(kind), 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 2, 0, 24, uint8_t(fromBelow ? 0 : 0x20)};
            out.insert(out.end(), data.begin(), data.end());
            return out;
        };
        check(works(tga(2, false, rows({2, 1, 0}, false))) && works(tga(2, true, rows({2, 1, 0}, true))), "a TGA file, its first or its last row first");
        Bytes runs{7};   // eight pixels one by one
        const Bytes bgr = rows({2, 1, 0}, true);
        runs.insert(runs.end(), bgr.begin(), bgr.end());
        const Bytes packed = tga(10, true, runs), again = read(packed) ? encodeLike(packed.data(), packed.size(), next) : Bytes{};
        check(read(packed) && same(*read(packed), was) && read(again) && same(*read(again), next), "and one that is packed as runs");
        const auto big = textureAt(ktx.data(), ktx.size());
        check(big && big->width == 4 && big->height == 2 && big->bytes == ktx.size() && !textureAt(ktx.data(), 60) && !textureAt(rgba.data(), rgba.size()), "how long such a file is");
        // Sixteen bits a pixel, the last of them for a hole.
        Bytes holes{0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 16, 0x21, 0x00, 0xFC, 0x00, 0x7C};
        const auto hole = read(holes);
        check(hole && !hole->opaque && at(*hole, 0, 0)[0] == 255 && at(*hole, 0, 0)[3] == 255 && at(*hole, 1, 0)[3] == 0 && encodeLike(holes.data(), 20, *hole).empty(), "a TGA file with holes");
        holes.resize(20); holes[12] = 1;   // the solid one alone, back as it was
        check(read(holes) && encodeLike(holes.data(), holes.size(), *read(holes)) == holes, "and what is solid in it stays so");
        // Several layers, one behind the other: only the first is read, and none is changed.
        Bytes deep = dds;
        deep[114] |= 0x20;
        check(read(deep) && encodeLike(deep.data(), deep.size(), next).empty(), "a DDS file with several layers isn't written over");
    }
    // ---- KTX files with smaller versions: as many as they say, each with its length before it, and rows filled up to four bytes.
    {
        const auto made = [](uint32_t format, int bytes, int side, uint32_t versions, uint8_t with) {
            Bytes out{0xAB, 'K', 'T', 'X', ' ', '1', '1', 0xBB, '\r', '\n', 0x1A, '\n'};
            for (const uint32_t v : {0x04030201u, 0x1401u, 1u, format, 0x8058u, format, uint32_t(side), uint32_t(side), 0u, 0u, 1u, versions, 0u}) le(out, v);
            for (uint32_t i = 0; i < versions; ++i, side = std::max(1, side / 2)) {
                const uint32_t row = uint32_t(side * bytes + 3) / 4 * 4;
                le(out, row * uint32_t(side));
                for (int y = 0; y < side; ++y) for (uint32_t x = 0; x < row; ++x) out.push_back(x < uint32_t(side * bytes) ? with : 0);
            }
            return out;
        };
        const auto changes = [&](Bytes file, int side, uint8_t to) {   // with another file right behind it
            const size_t own = file.size();
            const auto said = textureAt(file.data(), own);
            file.insert(file.end(), 200, 0x77);
            const auto size = textureAt(file.data(), file.size());
            const Bytes out = encodeLike(file.data(), file.size(), filled(side, side, [&](int, int) { return Rgba{to, to, to, 255}; }));
            return said && said->bytes == own && size && size->bytes == own && out.size() == file.size() && std::count(out.begin() + std::ptrdiff_t(own), out.end(), 0x77) == 200 ? Bytes(out.begin(), out.begin() + std::ptrdiff_t(own)) : Bytes{};
        };
        check(changes(made(0x1907, 3, 8, 4, 40), 8, 90) == made(0x1907, 3, 8, 4, 90), "a KTX file with all of its smaller versions, and nothing behind it");
        check(changes(made(0x1909, 1, 8, 2, 40), 8, 90) == made(0x1909, 1, 8, 2, 90), "one with only two of them");
        check(changes(made(0x1907, 3, 6, 1, 40), 6, 90) == made(0x1907, 3, 6, 1, 90) && read(made(0x1907, 3, 6, 1, 40)) && at(*read(made(0x1907, 3, 6, 1, 40)), 5, 5)[0] == 40, "and one whose rows are filled up");
    }
    // ---- Bare pixels in every kind that can be written, with their smaller versions.
    {
        const Image was = filled(32, 32, [](int x, int y) { return Rgba{x * 8, 200 - y * 4, 90, 255}; });
        const Image next = filled(32, 32, [](int x, int y) { return Rgba{40 + y * 5, x * 3, 180 - x * 2, 255}; });
        bool all = true, versions = true;
        for (int i = 1; i <= int(Pixels::AtcAlpha); ++i) {
            const Pixels pixels = Pixels(i);
            if (pixels == Pixels::Atc || pixels == Pixels::AtcAlpha || pixels == Pixels::Etc2Holes) continue;   // these are only read
            size_t whole = 0;
            for (int side = 32; side; side /= 2) whole += sizeOf({side, side, pixels, false});
            const Bytes empty(whole);
            const Bare what{32, 32, pixels, true};
            const Bytes a = encodeBare(what, empty.data(), empty.size(), was), b = a.empty() ? a : encodeBare(what, a.data(), a.size(), next);
            const bool isGrey = pixels == Pixels::Grey || pixels == Pixels::GreyAlpha || pixels == Pixels::Alpha;
            const auto p = decodeBare(what, a.data(), a.size()), q = decodeBare(what, b.data(), b.size());
            const auto far = [](const Image& one, const Image& two) { long sum = 0; for (size_t k = 0; k < one.rgba.size(); ++k) sum += std::abs(int(one.rgba[k]) - int(two.rgba[k])); return double(sum) / double(one.rgba.size()); };
            const bool works = a.size() == whole && b.size() == whole && p && q && (isGrey || (far(*p, was) < 9 && far(*q, next) < 9));
            if (!works) std::printf("       pixels %d: %zu of %zu bytes, off by %.1f and %.1f\n", i, a.size(), whole, p ? far(*p, was) : -1., q ? far(*q, next) : -1.);
            all = all && works;
            // The next smaller version is the same picture.
            const size_t first = sizeOf({32, 32, pixels, false});
            const auto half = decodeBare({16, 16, pixels, false}, b.data() + first, b.size() - first);
            const Image small = filled(16, 16, [&](int x, int y) { return at(next, x * 2, y * 2); });
            versions = versions && half && (isGrey || far(*half, small) < 14);
        }
        check(all, "bare pixels of every kind take another picture");
        check(versions, "and so do their smaller versions");
        // One figure on a sheet is changed: the squares around it stay as the game's makers packed them, in the smaller versions too.
        bool rest = true;
        for (const Pixels pixels : {Pixels::Etc1, Pixels::Etc2Alpha, Pixels::Dxt1, Pixels::Dxt3, Pixels::Dxt5}) {
            const Bare what{32, 32, pixels, true};
            const size_t first = sizeOf({32, 32, pixels, false}), second = sizeOf({16, 16, pixels, false}), square = first / 64;
            // Not as this writer would pack anything: each square is off by a little.
            Bytes old(first + second + sizeOf({8, 8, pixels, false}) + 3 * square);
            old = encodeBare(what, old.data(), old.size(), was);
            for (size_t i = square - 1; i < old.size(); i += square) old[i] ^= 0x5A;
            Image sheet = *decodeBare(what, old.data(), old.size());
            const Image untouched = sheet;
            for (int y = 9; y < 15; ++y) for (int x = 17; x < 23; ++x) { uint8_t* c = &sheet.rgba[size_t(y * 32 + x) * 4]; c[0] = 250; c[1] = 20; c[2] = 10; c[3] = 255; }
            const Bytes made = encodeBare(what, old.data(), old.size(), sheet);
            size_t others = 0, changed = 0, smaller = 0;
            for (size_t i = 0; i < 64 && made.size() == old.size(); ++i) {
                const bool isFigure = i / 8 >= 2 && i / 8 < 4 && i % 8 >= 4 && i % 8 < 6, isSame = !std::memcmp(&made[i * square], &old[i * square], square);
                (isFigure ? changed : others) += isFigure ? !isSame : isSame;
            }
            for (size_t i = 0; i < 16 && made.size() == old.size(); ++i) smaller += !std::memcmp(&made[first + i * square], &old[first + i * square], square);
            const bool works = changed == 4 && others == 60 && smaller >= 7 && smaller < 16 && encodeBare(what, old.data(), old.size(), untouched) == old;
            if (!works) std::printf("       pixels %d: %zu squares are new, %zu of 60 stayed, and %zu of 16 in the smaller version\n", int(pixels), changed, others, smaller);
            rest = rest && works;
        }
        check(rest, "of a packed sheet only the squares that show something new are packed again");
        check(encodeBare({30, 32, Pixels::Pvrtc4, false}, was.rgba.data(), was.rgba.size(), was).empty() && !sizeOf({0, 4, Pixels::Rgba8888, false}) && !decodeBare({32, 32, Pixels::Rgba8888, false}, was.rgba.data(), 100), "but not those that can't be");
    }
    // ---- Packed.
    {
        Bytes d;
        for (int i = 0; i < 64; ++i) le(d, i % 2 ? 0xF00F : 0x0F0F, 2);
        const Bytes file = pvr2(8, 8, 0x8010, d), gz = gzip(file, 31);
        const auto p = read(gz);
        check(p && p->width == 8 && near(at(*p, 0, 0), {0, 255, 0, 255}), "a PVR file packed as .gz");
        Image q = *p;
        remix(q, Remix::OtherColours);
        const Bytes made = encodeLike(gz.data(), gz.size(), q);
        check(made.size() > 2 && made[0] == 0x1F && read(made) && same(*read(made), q), "is packed the same way again");
        Bytes ccz{'C', 'C', 'Z', '!', 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, uint8_t(file.size())};
        const Bytes z = gzip(file, 15);
        ccz.insert(ccz.end(), z.begin(), z.end());
        const auto c = read(ccz);
        const Bytes again = c ? encodeLike(ccz.data(), ccz.size(), *c) : Bytes{};
        check(c && same(*c, *p) && again.size() > 16 && !std::memcmp(again.data(), ccz.data(), 16) && read(again) && same(*read(again), *p), "and .ccz, with its size in front");
        Bytes damaged = gz;
        damaged[damaged.size() - 6] ^= 0x55;   // its checksum
        check(!read(Bytes(gz.begin(), gz.end() - 12)) && !read(damaged), "a cut-off or damaged file is refused");
        ccz[5] = 1;
        check(!read(ccz), "and a .ccz that is packed in another way");
    }
    // ---- PNG: as large as before, also when Xcode has crushed the old one.
    {
        const Image p = filled(5, 3, [](int x, int y) { return Rgba{x * 40, y * 80, 0, 255}; });
        const Bytes png = encodePng(p), again = encodeLike(png.data(), png.size(), p);
        check(read(again) && same(*read(again), p) && encodeLike(png.data(), png.size(), filled(3, 5, [](int, int) { return Rgba{}; })).empty(), "a PNG file is written as one of the same size");
        Bytes crushed(png.begin(), png.begin() + 8);
        const uint8_t chunk[] = {0, 0, 0, 4, 'C', 'g', 'B', 'I', 0x50, 0, 0x20, 2, 0, 0, 0, 0};
        crushed.insert(crushed.end(), chunk, chunk + 16);
        crushed.insert(crushed.end(), png.begin() + 8, png.end());
        check(!encodeLike(crushed.data(), crushed.size(), p).empty(), "also in the place of a PNG that Xcode crushed");
        const Bytes jpeg{0xFF, 0xD8, 0xFF, 0xE0};
        // The smallest JPEG file: 8 x 8, one grey. The phone writes the new one.
        Bytes grey{0xFF, 0xD8, 0xFF, 0xDB, 0, 67, 0};
        grey.insert(grey.end(), 64, 1);
        const uint8_t rest[] = {0xFF, 0xC0, 0, 11, 8, 0, 8, 0, 8, 1, 1, 0x11, 0,   0xFF, 0xC4, 0, 20, 0x00, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                0xFF, 0xC4, 0, 20, 0x10, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,   0xFF, 0xDA, 0, 8, 1, 1, 0, 0, 63, 0, 0x3F, 0xFF, 0xD9};
        grey.insert(grey.end(), std::begin(rest), std::end(rest));
        const auto of = [](int side) { return filled(side, side, [](int, int) { return Rgba{1, 2, 3, 255}; }); };
        const bool before = encodeLike(grey.data(), grey.size(), of(8)).empty();
        setPlatformJpegEncoder([](const Image& picture) { return Bytes{0xFF, 0xD8, uint8_t(picture.width)}; });
        check(read(grey) && read(grey)->width == 8 && before && encodeLike(grey.data(), grey.size(), of(8)) == Bytes{0xFF, 0xD8, 8} && encodeLike(grey.data(), grey.size(), of(4)).empty(),
              "a JPEG file is written by the phone, in the same size");
        setPlatformJpegEncoder(nullptr);
        check(encodeLike(jpeg.data(), jpeg.size(), p).empty() && encodeLike(png.data(), 3, p).empty() && !decodeArt(nullptr, 0), "what can't be read is not written");
    }
    // ---- Figures on a sheet.
    {
        // Upright, the figure is 2 wide and 3 high: red at its top left, blue at its bottom right.
        const auto figure = [](int x, int y) { return x == 0 && y == 0 ? Rgba{255, 0, 0, 255} : x == 1 && y == 2 ? Rgba{0, 0, 255, 255} : Rgba{0, 255, 0, 255}; };
        const Rgba empty{};
        // Turned clockwise, its top left is at the top right; the other way, at the bottom left.
        const Image sheet = filled(10, 8, [&](int x, int y) {
            if (x >= 1 && x < 3 && y >= 1 && y < 4) return figure(x - 1, y - 1);
            if (x >= 5 && x < 8 && y >= 1 && y < 3) return figure(y - 1, 2 - (x - 5));
            if (x >= 5 && x < 8 && y >= 5 && y < 7) return figure(1 - (y - 5), x - 5);
            return empty;
        });
        const Image upright = filled(2, 3, figure);
        const auto a = cutOut(sheet, {1, 1, 2, 3, 0}), b = cutOut(sheet, {5, 1, 3, 2, 1}), c = cutOut(sheet, {5, 5, 3, 2, -1});
        check(a && same(*a, upright, 0) && a->opaque, "a figure is cut out of its sheet");
        check(b && same(*b, upright, 0) && c && same(*c, upright, 0), "and stands upright when it lay on its side, either way");
        check(cutOut(sheet, {0, 0, 3, 3}) && !cutOut(sheet, {0, 0, 3, 3})->opaque, "with the holes around it, if there are some");
        check(!cutOut(sheet, {1, -1, 2, 3}) && !cutOut(sheet, {9, 1, 2, 3}) && !cutOut(sheet, {-1, 1, 2, 3}) && !cutOut(sheet, {1, 1, 0, 3}) && !cutOut(sheet, {1, 1, 0x7FFFFFFF, 3}), "a place that is not on the sheet has none");
        for (int turn : {0, 1, -1}) {
            Image changed = sheet;
            const ArtPlace place = turn == 0 ? ArtPlace{1, 1, 2, 3, 0} : turn > 0 ? ArtPlace{5, 1, 3, 2, 1} : ArtPlace{5, 5, 3, 2, -1};
            const Image other = filled(2, 3, [](int x, int y) { return Rgba{x * 100, y * 100, 7, 255}; });
            bool rest = putInto(changed, place, other, false) && cutOut(changed, place) && same(*cutOut(changed, place), other);
            for (int y = 0; y < 8; ++y) for (int x = 0; x < 10; ++x)
                if (x < place.x || y < place.y || x >= place.x + place.w || y >= place.y + place.h) rest = rest && at(changed, x, y) == at(sheet, x, y);
            check(rest, turn == 0 ? "a picture takes a figure's place, and nothing beside it changes" : "also when the figure lies on its side");
        }
    }
    // ---- A picture of another shape.
    {
        const Image red = filled(40, 20, [](int, int) { return Rgba{255, 0, 0, 255}; });
        Image all = filled(10, 10, [](int, int) { return Rgba{0, 0, 0, 0}; });
        check(putInto(all, {0, 0, 10, 10}, red, false) && at(all, 5, 1)[3] == 0 && at(all, 5, 5) == Rgba{255, 0, 0, 255} && at(all, 0, 5) == Rgba{255, 0, 0, 255} && at(all, 5, 8)[3] == 0,
              "all of a wide picture, with nothing above and below it");
        Image cut = filled(10, 10, [](int, int) { return Rgba{0, 0, 0, 0}; });
        bool full = putInto(cut, {0, 0, 10, 10}, red, true);
        for (int y = 0; y < 10; ++y) for (int x = 0; x < 10; ++x) full = full && at(cut, x, y) == Rgba{255, 0, 0, 255};
        check(full, "or cut to fill the place, to its very edge");
        Image solid = filled(10, 10, [](int, int) { return Rgba{9, 9, 9, 255}; });
        check(putInto(solid, {0, 0, 10, 10}, red, false) && at(solid, 5, 1)[3] == 255, "a picture without holes gets none");
        const Image half = filled(8, 8, [](int x, int) { return x < 4 ? Rgba{200, 0, 0, 255} : Rgba{0, 0, 200, 255}; });
        Image small = filled(4, 4, [](int, int) { return Rgba{}; });
        check(putInto(small, {0, 0, 4, 4}, half, true) && near(at(small, 0, 0), {200, 0, 0, 255}) && near(at(small, 3, 3), {0, 0, 200, 255}), "left stays left when it shrinks");
        const auto thumb = shrunk(std::make_shared<Image>(half), 4);
        check(thumb && thumb->width == 4 && thumb->height == 4 && thumb->opaque && shrunk(thumb, 100) == thumb, "a small version for the museum's wall; a small picture stays as it is");
        const auto stripes = shrunk(std::make_shared<Image>(filled(64, 64, [](int x, int) { return x % 2 ? Rgba{200, 200, 200, 255} : Rgba{0, 0, 0, 255}; })), 8);
        check(stripes && near(at(*stripes, 4, 4), {100, 100, 100, 255}, 8), "fine stripes become grey, and don't flicker");
        const auto rare = shrunk(std::make_shared<Image>(filled(64, 64, [](int x, int) { return x % 8 == 3 || x % 8 == 4 ? Rgba{200, 200, 200, 255} : Rgba{0, 0, 0, 255}; })), 8);
        check(rare && near(at(*rare, 4, 4), {50, 50, 50, 255}, 14), "every pixel counts, not only those in the middle");
        const auto thin = shrunk(std::make_shared<Image>(filled(400, 1, [](int, int) { return Rgba{1, 2, 3, 255}; })), 40);
        check(thin && thin->width == 40 && thin->height == 1, "a very thin one keeps a row");
    }
    // ---- Remix.
    {
        const auto disc = [](int x, int y) { return (x - 32) * (x - 32) + (y - 32) * (y - 32) < 600 ? Rgba{220, 40, 30, 255} : Rgba{}; };
        const Image before = filled(64, 64, disc);
        for (const char* name : {"night", "grey", "comic", "big-pixels", "other-colors"}) {
            Remix how;
            Image p = before;
            bool kept = remixNamed(name, how);
            remix(p, how);
            bool changed = false;
            for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) {
                const Rgba c = at(p, x, y);
                changed = changed || c != at(before, x, y);
                kept = kept && c[0] <= c[3] && c[1] <= c[3] && c[2] <= c[3] && (disc(x, y)[3] || !c[3]);
            }
            check(changed && kept, (std::string("remix ") + name + ": something changes, and nothing appears where nothing was").c_str());
        }
        Remix how;
        check(!remixNamed("upside-down", how), "a remix that there isn't");
        Image p = before;
        remix(p, Remix::Grey);
        check(at(p, 32, 32)[0] == at(p, 32, 32)[1] && at(p, 32, 32)[1] == at(p, 32, 32)[2] && near(at(p, 32, 32), {93, 93, 93, 255}, 2), "black and white: as bright as the colour was");
        p = before;
        remix(p, Remix::OtherColours);
        check(at(p, 32, 32) == Rgba{30, 220, 40, 255}, "other colours: red becomes green");
        p = before;
        remix(p, Remix::Night);
        check(at(p, 32, 32)[0] < 110 && at(p, 32, 32)[2] > at(before, 32, 32)[2], "night: darker, and bluer");
        Image lamp = filled(4, 4, [](int, int) { return Rgba{255, 240, 60, 255}; });
        remix(lamp, Remix::Night);
        check(at(lamp, 1, 1)[0] > 200, "at night, a lamp still shines");
        p = before;
        remix(p, Remix::Comic);
        check(at(p, 8, 32)[0] < 80 && at(p, 32, 32)[0] > 200, "comic: a dark line around the figure, on its inside");
        p = before;
        remix(p, Remix::BigPixels);
        bool blocks = true;
        for (int y = 24; y < 39; ++y) for (int x = 24; x < 39; ++x) blocks = blocks && at(p, x, y) == at(p, x / 3 * 3, y / 3 * 3);
        for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) blocks = blocks && (at(p, x, y)[3] == 0 || at(p, x, y)[3] == 255);
        check(blocks, "big pixels: blocks of one colour, with hard edges");
        Image glass = filled(32, 32, [](int, int) { return Rgba{50, 50, 50, 100}; });
        remix(glass, Remix::BigPixels);
        check(near(at(glass, 5, 5), {50, 50, 50, 100}), "what is see-through all over stays so");
        remix(glass, Remix::Grey);
        check(near(at(glass, 5, 5), {50, 50, 50, 100}), "with every remix");
        const Image tiny = filled(12, 12, [](int x, int y) { return Rgba{x * 20, y * 20, 0, 255}; });
        Image dots = tiny;
        remix(dots, Remix::BigPixels);
        check(same(dots, tiny, 0), "a very small figure stays as it is, or nothing would be left of it");
        const auto shade = [](int v) { Image p = filled(4, 4, [v](int, int) { return Rgba{v, v, v, 255}; }); remix(p, Remix::Comic); return at(p, 1, 1)[0]; };
        check(shade(54) == shade(64) && shade(64) != shade(110), "comic: only a few shades are left");
        Image broken;
        broken.width = 4; broken.height = 4;
        broken.rgba = {255, 0, 0, 255};
        remix(broken, Remix::Grey);
        check(broken.rgba == Bytes{255, 0, 0, 255}, "a picture with too little in it is left alone");
        Image none;
        remix(none, Remix::Comic);
        check(none.rgba.empty(), "an empty picture is no harm");
    }
    // ---- Sounds.
    {
        using namespace Hydrogen::Runtime::Audio;
        const auto tone = [](int rate, int channels, double seconds, double pitch) {
            DecodedAudio a;
            a.sampleRate = rate; a.channels = channels;
            for (int i = 0; i < int(rate * seconds); ++i) {
                const auto v = int16_t(std::lround(12000 * std::sin(2 * M_PI * pitch * i / rate)));
                a.stereoPcm.push_back(v);
                a.stereoPcm.push_back(channels == 1 ? v : int16_t(-v));
            }
            return a;
        };
        // How often the sound crosses zero in a second, and how loud it is.
        const auto pitch = [](const DecodedAudio& a) {
            int crossings = 0;
            for (size_t i = 2; i < a.stereoPcm.size(); i += 2) crossings += (a.stereoPcm[i - 2] < 0) != (a.stereoPcm[i] < 0);
            return double(crossings) / 2 / (double(a.stereoPcm.size() / 2) / a.sampleRate);
        };
        const auto loud = [](const DecodedAudio& a) { int most = 0; for (int16_t v : a.stereoPcm) most = std::max(most, std::abs(int(v))); return most; };
        const DecodedAudio sound = tone(44100, 2, 0.5, 440);
        {
            Mixer mixer;
            const auto pcm = std::make_shared<const std::vector<int16_t>>(sound.stereoPcm);
            mixer.play(pcm, 44100, {});
            check(mixer.collectSounds(true).empty(), "museum capture starts off");
            mixer.play(pcm, 44100, {});
            mixer.play(pcm, 44100, {});
            const auto clips = mixer.collectSounds(false);
            check(clips.size() == 1 && clips[0].pcm == pcm && clips[0].rate == 44100, "museum retains one copy of a repeated clip");
            mixer.play(pcm, 44100, {});
            check(mixer.collectSounds(false).empty(), "disabling collection drains and stops it");
        }
        const Bytes wave = waveFile(sound);
        const DecodedAudio back = decode(wave.data(), wave.size());
        check(back.sampleRate == 44100 && back.channels == 2 && back.stereoPcm == sound.stereoPcm, "a sound written as .wav is heard as it was");
        const Bytes low = waveFile(tone(22050, 1, 0.5, 300));
        const Bytes made = soundLike(low.data(), low.size(), wave.data(), wave.size());
        const DecodedAudio heard = decode(made.data(), made.size());
        check(heard.sampleRate == 22050 && heard.channels == 1 && std::fabs(heard.duration - 0.5) < 0.01, "in the place of another it has that one's rate and channels, and its own length");
        const Bytes mono = waveFile(tone(44100, 1, 0.5, 440)), again = soundLike(low.data(), low.size(), mono.data(), mono.size());
        const DecodedAudio same = decode(again.data(), again.size());
        check(std::fabs(pitch(same) - 440) < 8 && loud(same) > 11000, "and still the same pitch and loudness");
        const Bytes high = waveFile(tone(44100, 1, 0.5, 15000)), quiet = soundLike(low.data(), low.size(), high.data(), high.size());
        check(loud(decode(quiet.data(), quiet.size())) < 4000, "what is too high for the lower rate doesn't whistle");
        const Bytes up = soundLike(wave.data(), wave.size(), low.data(), low.size());
        const DecodedAudio finer = decode(up.data(), up.size());
        check(finer.sampleRate == 44100 && std::fabs(pitch(finer) - 300) < 8, "to a higher rate as well");
        // The other plain kinds. Only their first bytes count as long as nothing can be read out of them.
        for (const char* first : {"caff", "FORM"}) {
            const Bytes empty(first, first + 4), whole = soundLike(empty.data(), empty.size(), wave.data(), wave.size());
            const DecodedAudio kept = decode(whole.data(), whole.size());
            check(whole.size() > 4 && !std::memcmp(whole.data(), first, 4) && kept.sampleRate == 44100 && kept.channels == 2 &&
                      std::equal(kept.stereoPcm.begin(), kept.stereoPcm.end(), sound.stereoPcm.begin(), sound.stereoPcm.end(), [](int a, int b) { return std::abs(a - b) <= 1; }),
                  "a .caf and an .aif stay one, and are heard as they were");
            const Bytes small = soundLike(empty.data(), empty.size(), low.data(), low.size()), placed = soundLike(small.data(), small.size(), mono.data(), mono.size());
            const DecodedAudio there = decode(placed.data(), placed.size());
            check(there.sampleRate == 22050 && there.channels == 1 && std::fabs(pitch(there) - 440) < 8, "with the rate and channels of the one before");
        }
        const Bytes mp3{'I', 'D', '3', 4, 0, 0, 0, 0, 0, 0, 0, 0}, mp4{0, 0, 0, 16, 'f', 't', 'y', 'p', 'M', '4', 'A', ' '};
        check(soundLike(mp3.data(), mp3.size(), wave.data(), wave.size()).empty() && soundLike(mp4.data(), mp4.size(), wave.data(), wave.size()).empty(),
              "a packed sound isn't replaced by a plain one, which a game's own code can't read");
        const Bytes ogg{'O', 'g', 'g', 'S', 0, 0, 0, 0, 0, 0, 0, 0}, none{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
        check(soundLike(ogg.data(), ogg.size(), wave.data(), wave.size()).empty() && soundLike(wave.data(), wave.size(), none.data(), none.size()).empty() &&
              soundLike(nullptr, 0, wave.data(), wave.size()).empty() && waveFile({}).empty(), "nor an Ogg file, and what is no sound is refused");
        // Quiet frames of an .mp3 (128 kbit, 44100 a second, two channels), without anything in front of them.
        Bytes packed;
        for (int i = 0; i < 6; ++i) { packed.insert(packed.end(), {0xFF, 0xFB, 0x90, 0x00}); packed.resize(packed.size() + 413); }
        Bytes other = packed;
        other.insert(other.begin(), {'I', 'D', '3', 3, 0, 0, 0, 0, 0, 0});
        const Bytes adts{0xFF, 0xF1, 0x50, 0x80, 0, 0, 0, 0, 0, 0, 0, 0};
        check(soundLike(packed.data(), packed.size(), other.data(), other.size()) == other && soundLike(other.data(), other.size(), packed.data(), packed.size()) == packed, "an .mp3 takes the place of another as it is");
        check(soundLike(adts.data(), adts.size(), packed.data(), packed.size()).empty() && soundLike(ogg.data(), ogg.size(), packed.data(), packed.size()).empty(), "but not that of another packed kind, even one that starts nearly the same");
        DecodedAudio unread = sound;
        unread.silent = true;   // only its length is known
        check(waveFile(unread).empty(), "silence in the place of a sound that can't be read isn't written");
        check(decode(waveFile(sound, 0, 6).data(), waveFile(sound, 0, 6).size()).stereoPcm == sound.stereoPcm, "never more than two channels");
        // Two sides that are each other's opposite: nothing is left of them in the middle.
        check(loud(heard) == 0, "one channel is the mean of both sides");
        DecodedAudio steady;
        steady.sampleRate = 44100; steady.channels = 1; steady.stereoPcm.assign(2000, 9000);
        const Bytes level = waveFile(steady, 22050, 1);
        const DecodedAudio even = decode(level.data(), level.size());
        check(even.stereoPcm.size() == 1000 && std::all_of(even.stereoPcm.begin(), even.stereoPcm.end(), [](int v) { return v == 9000; }), "a steady level stays one, up to both ends");
        // What other programs go by in the headers.
        const auto number = [](const Bytes& file, size_t from, int size, bool bigFirst) { uint64_t v = 0; for (int i = 0; i < size; ++i) v = v << 8 | file[from + size_t(bigFirst ? i : size - 1 - i)]; return v; };
        const size_t frames = sound.stereoPcm.size() / 2, bytes = frames * 4;
        check(wave.size() == 44 + bytes && number(wave, 4, 4, false) == wave.size() - 8 && number(wave, 28, 4, false) == 44100 * 4 && number(wave, 32, 2, false) == 4 && number(wave, 40, 4, false) == bytes,
              "a .wav says how long it is and how much of it a second takes");
        const char* caff = "caff"; const char* form = "FORM";
        const Bytes caf = soundLike(reinterpret_cast<const uint8_t*>(caff), 4, wave.data(), wave.size()), aif = soundLike(reinterpret_cast<const uint8_t*>(form), 4, wave.data(), wave.size());
        check(caf.size() == 68 + bytes && number(caf, 36, 4, true) == 4 && number(caf, 40, 4, true) == 1 && number(caf, 56, 8, true) == 4 + bytes, "a .caf as well");
        check(aif.size() == 54 + bytes && number(aif, 4, 4, true) == aif.size() - 8 && number(aif, 22, 4, true) == frames && number(aif, 42, 4, true) == 8 + bytes, "and an .aif");
    }
    return 0;
}
