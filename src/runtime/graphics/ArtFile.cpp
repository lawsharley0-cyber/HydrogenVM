// Reading and writing a game's picture files. See ArtFile.hpp.
#include "runtime/graphics/ArtFile.hpp"
#include "runtime/graphics/TextureCodecs.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <zlib.h>

namespace Hydrogen::Graphics {
namespace {

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint32_t be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }

// ---- Plain colours: `bytes` a pixel, and each channel's bits in it.
struct Channel { int shift = 0, bits = 0; };
struct Plain { int bytes = 0; Channel r, g, b, a; bool grey = false; };
constexpr Plain k4444{2, {12, 4}, {8, 4}, {4, 4}, {0, 4}}, k5551{2, {11, 5}, {6, 5}, {1, 5}, {0, 1}}, k565{2, {11, 5}, {5, 6}, {0, 5}, {}},
    k8888{4, {0, 8}, {8, 8}, {16, 8}, {24, 8}}, kBgra{4, {16, 8}, {8, 8}, {0, 8}, {24, 8}}, k888{3, {0, 8}, {8, 8}, {16, 8}, {}},
    kGrey{1, {0, 8}, {0, 8}, {0, 8}, {}, true}, kGreyAlpha{2, {0, 8}, {0, 8}, {0, 8}, {8, 8}, true}, kAlpha{1, {}, {}, {}, {0, 8}};

uint8_t channel(uint32_t v, Channel c, uint8_t missing) {
    if (!c.bits) return missing;
    const uint32_t most = (1u << c.bits) - 1;
    return uint8_t((((v >> c.shift) & most) * 255 + most / 2) / most);
}
uint32_t packed(uint8_t v, Channel c) {
    const uint32_t most = (1u << c.bits) - 1;
    return c.bits ? ((v * most + 127) / 255) << c.shift : 0;
}

constexpr uint32_t kEtc = 0x9274;    // ETC2, which reads ETC1 too

struct Texture {
    int width = 0, height = 0;
    size_t start = 0, size = 0;      // of the largest picture, in the file
    std::optional<Plain> plain;      // else a compressed one, by its OpenGL ES number
    uint32_t compressed = 0;
    bool premultiplied = false, smaller = false;   // `smaller`: smaller versions of it follow
    bool several = false;            // the sides of a cube, or a stack: only the first is read
};

std::optional<Plain> plainOfVersion3(uint32_t names, uint32_t bits) {
    const auto is = [&](const char* n, uint32_t b) { return !std::memcmp(n, &names, 4) && bits == b; };   // both little-endian
    if (is("rgba", 0x08080808)) return k8888;
    if (is("bgra", 0x08080808)) return kBgra;
    if (is("rgba", 0x04040404)) return k4444;
    if (is("rgba", 0x01050505)) return k5551;
    if (is("rgb\0", 0x00050605)) return k565;
    if (is("rgb\0", 0x00080808)) return k888;
    if (is("l\0\0\0", 0x00000008)) return kGrey;
    if (is("la\0\0", 0x00000808)) return kGreyAlpha;
    if (is("a\0\0\0", 0x00000008)) return kAlpha;
    return std::nullopt;
}

std::optional<Texture> texture(const uint8_t* d, size_t n) {
    Texture t;
    if (n >= 52 && le32(d) == 52 && le32(d + 44) == 0x21525650) {   // "PVR!"
        t.height = int(std::min(le32(d + 4), 1u << 20)); t.width = int(std::min(le32(d + 8), 1u << 20));
        t.start = 52;
        t.smaller = le32(d + 12) > 0;
        const uint32_t kind = le32(d + 16) & 0xFF;
        const bool alpha = le32(d + 16) & 0x8000 || le32(d + 40);
        t.several = le32(d + 16) & 0x5000 || le32(d + 48) > 1;
        switch (kind) {
            case 0x10: t.plain = k4444; break;
            case 0x11: t.plain = k5551; break;
            case 0x12: t.plain = k8888; break;
            case 0x13: t.plain = k565; break;
            case 0x15: t.plain = k888; break;
            case 0x16: t.plain = kGrey; break;
            case 0x17: t.plain = kGreyAlpha; break;
            case 0x1A: t.plain = kBgra; break;
            case 0x1B: t.plain = kAlpha; break;
            case 0x0C: case 0x18: t.compressed = alpha ? 0x8C03 : 0x8C01; break;
            case 0x0D: case 0x19: t.compressed = alpha ? 0x8C02 : 0x8C00; break;
            case 0x36: t.compressed = kEtc; break;
            default: return std::nullopt;
        }
    } else if (n >= 52 && le32(d) == 0x03525650) {   // "PVR\3"
        t.premultiplied = le32(d + 4) & 2;
        t.height = int(std::min(le32(d + 24), 1u << 20)); t.width = int(std::min(le32(d + 28), 1u << 20));
        t.smaller = le32(d + 44) > 1;
        t.several = le32(d + 32) > 1 || le32(d + 36) > 1 || le32(d + 40) > 1;
        const uint32_t more = le32(d + 48);
        if (more > n - 52) return std::nullopt;
        t.start = 52 + size_t(more);
        if (const uint32_t bits = le32(d + 12)) t.plain = plainOfVersion3(le32(d + 8), bits);
        else switch (le32(d + 8)) {
            case 0: t.compressed = 0x8C01; break;
            case 1: t.compressed = 0x8C03; break;
            case 2: t.compressed = 0x8C00; break;
            case 3: t.compressed = 0x8C02; break;
            case 6: case 22: t.compressed = kEtc; break;
            case 23: t.compressed = 0x9278; break;
            case 24: t.compressed = 0x9276; break;
            default: break;
        }
        if (!t.plain && !t.compressed) return std::nullopt;
    } else if (n >= 16 && !std::memcmp(d, "PKM 10", 6)) {
        t.width = int(be16(d + 12)); t.height = int(be16(d + 14));
        // The size that is stored is a whole number of 4x4 blocks; the picture may be a little smaller.
        t.start = 16;
        t.compressed = kEtc;
    } else {
        return std::nullopt;
    }
    if (t.width <= 0 || t.height <= 0 || t.width > kLongestArt || t.height > kLongestArt) return std::nullopt;
    const auto size = t.plain ? std::optional<size_t>(size_t(t.width) * size_t(t.height) * size_t(t.plain->bytes))
                              : compressedTextureSize(t.compressed, t.width, t.height);
    if (!size || *size > n - t.start) return std::nullopt;
    t.size = *size;
    return t;
}

uint8_t over(int v, int a) { return uint8_t((v * a + 127) / 255); }

ImagePtr read(const uint8_t* d, size_t n) {
    const auto t = texture(d, n);
    if (!t) return nullptr;
    auto image = std::make_shared<Image>();
    image->width = t->width; image->height = t->height;
    const size_t pixels = size_t(t->width) * size_t(t->height);
    const uint8_t* from = d + t->start;
    if (t->plain) {
        const Plain& p = *t->plain;
        image->rgba.resize(pixels * 4);
        for (size_t i = 0; i < pixels; ++i, from += p.bytes) {
            uint32_t v = 0;
            for (int b = 0; b < p.bytes; ++b) v |= uint32_t(from[b]) << (8 * b);
            uint8_t* o = &image->rgba[i * 4];
            o[0] = channel(v, p.r, 255); o[1] = channel(v, p.g, 255); o[2] = channel(v, p.b, 255); o[3] = channel(v, p.a, 255);
        }
    } else {
        auto decoded = decodeCompressedTexture(t->compressed, t->width, t->height, {from, t->size});
        if (!decoded || decoded->rgba.size() != pixels * 4) return nullptr;
        image->rgba = std::move(decoded->rgba);
    }
    image->opaque = true;
    for (size_t i = 0; i < image->rgba.size(); i += 4) {
        uint8_t* o = &image->rgba[i];
        if (o[3] == 255) continue;
        image->opaque = false;
        for (int c = 0; c < 3; ++c) o[c] = t->premultiplied ? std::min(o[c], o[3]) : over(o[c], o[3]);
    }
    return image;
}

// ---- .gz and .ccz (Cocos2D's: 16 bytes, then a zlib stream).
enum class Wrap { None, Gzip, Ccz };
Wrap wrapOf(const uint8_t* d, size_t n) {
    if (n > 18 && d[0] == 0x1F && d[1] == 0x8B) return Wrap::Gzip;
    if (n > 18 && !std::memcmp(d, "CCZ!", 4) && !be16(d + 4)) return Wrap::Ccz;
    return Wrap::None;
}
constexpr size_t kMostUnwrapped = size_t(kLongestArt) * kLongestArt * 4 * 2;   // with its smaller versions
bool unwrapped(Wrap wrap, const uint8_t* d, size_t n, std::vector<uint8_t>& out) {
    if (wrap == Wrap::Ccz) { d += 16; n -= 16; }
    z_stream z{};
    if (inflateInit2(&z, wrap == Wrap::Gzip ? 31 : 15) != Z_OK) return false;
    z.next_in = const_cast<Bytef*>(d);
    z.avail_in = uInt(std::min<size_t>(n, 1u << 30));
    int status = Z_OK;
    while (status == Z_OK && out.size() < kMostUnwrapped) {
        const size_t had = out.size();
        out.resize(std::min(kMostUnwrapped, std::max<size_t>(had * 2, 1u << 16)));
        z.next_out = out.data() + had;
        z.avail_out = uInt(out.size() - had);
        status = inflate(&z, Z_NO_FLUSH);
        const size_t got = out.size() - had - z.avail_out;
        out.resize(had + got);
        if (!got && status == Z_OK) break;
    }
    inflateEnd(&z);
    return status == Z_STREAM_END;
}
std::vector<uint8_t> wrapped(Wrap wrap, const uint8_t* original, const std::vector<uint8_t>& plain) {
    z_stream z{};
    if (deflateInit2(&z, 6, Z_DEFLATED, wrap == Wrap::Gzip ? 31 : 15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return {};
    std::vector<uint8_t> out;
    if (wrap == Wrap::Ccz) {
        out.assign(original, original + 12);
        for (int i = 3; i >= 0; --i) out.push_back(uint8_t(plain.size() >> (8 * i)));
    }
    const size_t head = out.size();
    out.resize(head + deflateBound(&z, uLong(plain.size())) + 32);
    z.next_in = const_cast<Bytef*>(plain.data());
    z.avail_in = uInt(plain.size());
    z.next_out = out.data() + head;
    z.avail_out = uInt(out.size() - head);
    const int status = deflate(&z, Z_FINISH);
    out.resize(out.size() - z.avail_out);
    deflateEnd(&z);
    return status == Z_STREAM_END ? out : std::vector<uint8_t>{};
}

// How large a PNG, JPEG, GIF, BMP or WebP says that it is, without unpacking it: a file of a few kilobytes can ask for
// gigabytes. Nothing for any other kind.
struct Size { int width = 0, height = 0; };
std::optional<Size> sizeSaid(const uint8_t* d, size_t n) {
    const auto le = [d](size_t at, int bytes) { uint32_t v = 0; for (int i = 0; i < bytes; ++i) v |= uint32_t(d[at + size_t(i)]) << (8 * i); return v; };
    const auto be = [d](size_t at) { return uint32_t(be16(d + at)) << 16 | uint32_t(be16(d + at + 2)); };
    // Far more than any picture has, and the same for everything larger: a size is only compared.
    const auto size = [](uint32_t w, uint32_t h) { return Size{int(std::min(w, 1u << 30)), int(std::min(h, 1u << 30))}; };
    if (n >= 8 && d[0] == 0x89 && !std::memcmp(d + 1, "PNG", 3)) {
        // Each header counts, as in decodePng: a second one would have the last word there.
        std::optional<Size> most;
        for (size_t at = 8; at + 20 <= n; at += 12 + size_t(be(at))) {
            if (size_t(be(at)) > n - at) break;
            if (!std::memcmp(d + at + 4, "IEND", 4)) break;
            if (std::memcmp(d + at + 4, "IHDR", 4)) continue;
            const Size one = size(be(at + 8), be(at + 12));
            most = most ? Size{std::max(most->width, one.width), std::max(most->height, one.height)} : one;
        }
        return most;
    }
    if (n >= 4 && d[0] == 0xFF && d[1] == 0xD8) {
        for (size_t at = 2; at + 9 <= n;) {
            if (d[at] != 0xFF) return std::nullopt;
            const uint8_t kind = d[at + 1];
            if (kind == 0xFF) { ++at; continue; }   // filling
            if (kind >= 0xC0 && kind <= 0xCF && kind != 0xC4 && kind != 0xC8 && kind != 0xCC) return size(be16(d + at + 7), be16(d + at + 5));
            if (kind == 0xD9 || kind == 0xDA) return std::nullopt;
            at += kind == 0x01 || (kind >= 0xD0 && kind <= 0xD8) ? 2 : 2 + size_t(be16(d + at + 2));
        }
        return std::nullopt;
    }
    if (n >= 10 && !std::memcmp(d, "GIF8", 4)) return size(le(6, 2), le(8, 2));
    if (n >= 26 && d[0] == 'B' && d[1] == 'M') {
        if (le(14, 4) == 12) return size(le(18, 2), le(20, 2));
        const uint32_t w = le(18, 4), h = le(22, 4);
        return size(w, h >> 31 ? 0u - h : h);   // a height below zero: the first row comes first
    }
    if (n >= 30 && !std::memcmp(d, "RIFF", 4) && !std::memcmp(d + 8, "WEBP", 4)) {
        if (!std::memcmp(d + 12, "VP8X", 4)) return size(le(24, 3) + 1, le(27, 3) + 1);
        if (!std::memcmp(d + 12, "VP8L", 4)) return size((le(21, 4) & 0x3FFF) + 1, (le(21, 4) >> 14 & 0x3FFF) + 1);
        if (!std::memcmp(d + 12, "VP8 ", 4)) return size(le(26, 2) & 0x3FFF, le(28, 2) & 0x3FFF);
    }
    return std::nullopt;
}

// The middle of `width` x `height` pixels of a smaller or larger version of `from`: each is the mean of what lies under it.
// Where that version ends, nothing is left. `sx` and `sy`: how much larger it is than `from`.
Image resized(const Image& from, double sx, double sy, int width, int height) {
    Image out;
    out.width = width; out.height = height;
    out.rgba.resize(size_t(width) * size_t(height) * 4);
    struct Share { int first = 0; std::vector<float> weights; };
    const auto shares = [](int size, int source, double scale) {
        std::vector<Share> all(static_cast<size_t>(size));
        const double step = 1 / scale, origin = (source - size * step) / 2, reach = std::max(step, 1.0);
        for (int i = 0; i < size; ++i) {
            // Shrinking: all that lies under the pixel. Growing: between the two nearest.
            const double middle = origin + (i + 0.5) * step;
            Share& s = all[size_t(i)];
            s.first = int(std::floor(middle - reach));
            if (middle < 0 || middle > source) continue;
            float sum = 0;
            for (int p = s.first; p <= int(std::ceil(middle + reach)); ++p) {
                const float w = float(std::max(0.0, 1 - std::fabs(p + 0.5 - middle) / reach));
                s.weights.push_back(w);
                sum += w;
            }
            for (float& w : s.weights) w /= sum;
        }
        return all;
    };
    const auto across = shares(width, from.width, sx), down = shares(height, from.height, sy);
    // Along the rows first, then the columns.
    std::vector<float> rows(size_t(from.height) * size_t(width) * 4);
    for (int y = 0; y < from.height; ++y)
        for (int x = 0; x < width; ++x) {
            const Share& s = across[size_t(x)];
            float* o = &rows[(size_t(y) * size_t(width) + size_t(x)) * 4];
            for (size_t k = 0; k < s.weights.size(); ++k) {
                const int p = std::clamp(s.first + int(k), 0, from.width - 1);
                const uint8_t* c = &from.rgba[(size_t(y) * size_t(from.width) + size_t(p)) * 4];
                for (int i = 0; i < 4; ++i) o[i] += float(c[i]) * s.weights[k];
            }
        }
    for (int y = 0; y < height; ++y) {
        const Share& s = down[size_t(y)];
        for (int x = 0; x < width; ++x) {
            float sum[4] = {};
            for (size_t k = 0; k < s.weights.size(); ++k) {
                const int p = std::clamp(s.first + int(k), 0, from.height - 1);
                const float* c = &rows[(size_t(p) * size_t(width) + size_t(x)) * 4];
                for (int i = 0; i < 4; ++i) sum[i] += c[i] * s.weights[k];
            }
            uint8_t* o = &out.rgba[(size_t(y) * size_t(width) + size_t(x)) * 4];
            for (int i = 0; i < 4; ++i) o[i] = uint8_t(std::lround(std::min(sum[i], 255.f)));
            for (int i = 0; i < 3; ++i) o[i] = std::min(o[i], o[3]);
        }
    }
    return out;
}

bool onSheet(const Image& sheet, ArtPlace p) {
    return p.x >= 0 && p.y >= 0 && p.w > 0 && p.h > 0 && p.w <= sheet.width - p.x && p.h <= sheet.height - p.y &&
           sheet.rgba.size() >= size_t(sheet.width) * size_t(sheet.height) * 4;
}

// Where in the sheet's bytes the upright figure's pixel (x, y) lies. Turned clockwise, the figure's left side is at the top.
size_t onPlace(const Image& sheet, ArtPlace p, int x, int y) {
    const int sx = p.turn > 0 ? p.w - 1 - y : p.turn < 0 ? y : x, sy = p.turn > 0 ? x : p.turn < 0 ? p.h - 1 - x : y;
    return (size_t(p.y + sy) * size_t(sheet.width) + size_t(p.x + sx)) * 4;
}

std::mutex jpegMu;
std::function<std::vector<uint8_t>(const Image&)> jpegEncoder;

} // namespace

void setPlatformJpegEncoder(std::function<std::vector<uint8_t>(const Image&)> encoder) {
    std::lock_guard<std::mutex> lk(jpegMu);
    jpegEncoder = std::move(encoder);
}

ImagePtr decodeArt(const uint8_t* data, size_t n) {
    if (!data || !n) return nullptr;
    if (ImagePtr image = read(data, n)) return image;
    if (const Wrap wrap = wrapOf(data, n); wrap != Wrap::None) {
        std::vector<uint8_t> plain;
        return unwrapped(wrap, data, n, plain) ? read(plain.data(), plain.size()) : nullptr;
    }
    const auto said = sizeSaid(data, n);
    if (!said || said->width > kLongestArt || said->height > kLongestArt) return nullptr;
    ImagePtr image = decodeImage(data, n);
    return image && image->width > 0 && image->height > 0 && image->width <= kLongestArt && image->height <= kLongestArt ? image : nullptr;
}

std::vector<uint8_t> encodeLike(const uint8_t* original, size_t n, const Image& picture) {
    if (!original || picture.rgba.size() < size_t(picture.width) * size_t(picture.height) * 4 || picture.width <= 0 || picture.height <= 0) return {};
    if (const Wrap wrap = wrapOf(original, n); wrap != Wrap::None) {
        std::vector<uint8_t> plain;
        if (!unwrapped(wrap, original, n, plain)) return {};
        const std::vector<uint8_t> made = encodeLike(plain.data(), plain.size(), picture);
        return made.empty() ? made : wrapped(wrap, original, made);
    }
    if (const auto t = texture(original, n)) {
        if (!t->plain || t->several || t->width != picture.width || t->height != picture.height) return {};
        std::vector<uint8_t> out(original, original + n);
        const auto write = [&](size_t at, const Image& image) {
            const Plain& p = *t->plain;
            uint8_t* to = out.data() + at;
            for (size_t i = 0; i < size_t(image.width) * size_t(image.height); ++i, to += p.bytes) {
                const uint8_t* c = &image.rgba[i * 4];
                uint8_t s[3];
                for (int k = 0; k < 3; ++k) s[k] = t->premultiplied || !p.a.bits ? c[k] : c[3] ? uint8_t(std::min(255, (c[k] * 255 + c[3] / 2) / c[3])) : 0;
                const uint32_t v = p.grey ? packed(uint8_t((s[0] * 77 + s[1] * 150 + s[2] * 29) >> 8), p.r) | packed(c[3], p.a)
                                          : packed(s[0], p.r) | packed(s[1], p.g) | packed(s[2], p.b) | packed(c[3], p.a);
                for (int b = 0; b < p.bytes; ++b) to[b] = uint8_t(v >> (8 * b));
            }
        };
        write(t->start, picture);
        // Its smaller versions, which the game draws from further away.
        if (t->smaller) {
            size_t at = t->start + t->size;
            int w = t->width, h = t->height;
            while (w > 1 || h > 1) {
                const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
                const size_t size = size_t(nw) * size_t(nh) * size_t(t->plain->bytes);
                if (at + size > n) break;
                write(at, resized(picture, double(nw) / picture.width, double(nh) / picture.height, nw, nh));   // a long one's last versions are narrower than itself
                at += size;
                w = nw; h = nh;
            }
        }
        return out;
    }
    if (n >= 24 && original[0] == 0x89 && original[1] == 'P') {
        const auto size = [original](int at) { return int(be16(original + at) << 16 | be16(original + at + 2)); };
        // IHDR comes first, but for the chunk that Xcode puts before it.
        const int head = !std::memcmp(original + 12, "CgBI", 4) && n >= 40 ? 32 : 16;
        return size(head) == picture.width && size(head + 4) == picture.height ? encodePng(picture) : std::vector<uint8_t>{};
    }
    if (n >= 3 && original[0] == 0xFF && original[1] == 0xD8) {
        std::function<std::vector<uint8_t>(const Image&)> encoder;
        { std::lock_guard<std::mutex> lk(jpegMu); encoder = jpegEncoder; }
        const auto old = sizeSaid(original, n);
        return encoder && old && old->width == picture.width && old->height == picture.height ? encoder(picture) : std::vector<uint8_t>{};
    }
    return {};
}

ImagePtr cutOut(const Image& sheet, ArtPlace p) {
    if (!onSheet(sheet, p)) return nullptr;
    auto out = std::make_shared<Image>();
    out->width = p.turn ? p.h : p.w; out->height = p.turn ? p.w : p.h;
    out->rgba.resize(size_t(p.w) * size_t(p.h) * 4);
    out->opaque = true;
    for (int y = 0; y < out->height; ++y)
        for (int x = 0; x < out->width; ++x) {
            const uint8_t* c = &sheet.rgba[onPlace(sheet, p, x, y)];
            std::memcpy(&out->rgba[(size_t(y) * size_t(out->width) + size_t(x)) * 4], c, 4);
            out->opaque = out->opaque && c[3] == 255;
        }
    return out;
}

ImagePtr shrunk(const ImagePtr& picture, int longest) {
    if (!picture || longest <= 0 || std::max(picture->width, picture->height) <= longest) return picture;
    const double scale = double(longest) / std::max(picture->width, picture->height);
    auto out = std::make_shared<Image>(resized(*picture, scale, scale, std::max(1, int(std::lround(picture->width * scale))), std::max(1, int(std::lround(picture->height * scale)))));
    out->opaque = picture->opaque;
    return out;
}

bool putInto(Image& sheet, ArtPlace p, const Image& picture, bool fill) {
    if (!onSheet(sheet, p) || picture.width <= 0 || picture.height <= 0 || picture.width > kLongestArt * 4 || picture.height > kLongestArt * 4 ||
        picture.rgba.size() < size_t(picture.width) * size_t(picture.height) * 4) return false;
    const int w = p.turn ? p.h : p.w, h = p.turn ? p.w : p.h;
    const double sx = double(w) / picture.width, sy = double(h) / picture.height;
    const double scale = fill ? std::max(sx, sy) : std::min(sx, sy);
    const Image upright = resized(picture, scale, scale, w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) std::memcpy(&sheet.rgba[onPlace(sheet, p, x, y)], &upright.rgba[(size_t(y) * size_t(w) + size_t(x)) * 4], 4);
    // A picture that had no holes gets none: a game may not expect them.
    if (sheet.opaque)
        for (size_t i = 3; i < sheet.rgba.size(); i += 4) sheet.rgba[i] = 255;
    return true;
}

// ---- Remix.
bool remixNamed(const std::string& name, Remix& how) {
    static constexpr const char* kNames[] = {"night", "grey", "comic", "big-pixels", "other-colors"};
    for (size_t i = 0; i < std::size(kNames); ++i) if (name == kNames[i]) { how = Remix(i); return true; }
    return false;
}

namespace {
using Colour = std::array<float, 3>;   // 0...1
float grey(const Colour& c) { return c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f; }
Colour night(const Colour& c) {
    // Moonlight: dim and blue. What is bright and warm glows on, as a lamp or a window would.
    const float y = grey(c), warm = std::clamp((c[0] + c[1]) / 2 - c[2] * 0.8f, 0.f, 1.f), glow = std::min(1.f, warm * warm * 1.6f) * std::clamp((y - 0.45f) * 2, 0.f, 1.f);
    const Colour moon{(y * 0.55f + c[0] * 0.45f) * 0.34f, (y * 0.55f + c[1] * 0.45f) * 0.44f, (y * 0.55f + c[2] * 0.45f) * 0.78f};
    Colour out;
    for (size_t i = 0; i < 3; ++i) out[i] = moon[i] + (c[i] - moon[i]) * glow;
    return out;
}
Colour other(const Colour& c) { return {c[2], c[0], c[1]}; }   // a third of the way around the colours: red becomes green

template <class F> void eachPixel(Image& p, F&& change) {
    for (size_t i = 0; i + 3 < p.rgba.size(); i += 4) {
        uint8_t* c = &p.rgba[i];
        if (!c[3]) continue;
        const float a = float(c[3]);
        const Colour out = change(Colour{float(c[0]) / a, float(c[1]) / a, float(c[2]) / a});
        for (size_t k = 0; k < 3; ++k) c[k] = uint8_t(std::lround(std::clamp(out[k], 0.f, 1.f) * a));
    }
}

void bigPixels(Image& p) {
    const int side = std::min(p.width, p.height), block = side >= 128 ? 4 : side >= 64 ? 3 : side >= 16 ? 2 : 1;
    for (int y0 = 0; y0 < p.height; y0 += block)
        for (int x0 = 0; x0 < p.width; x0 += block) {
            const int x1 = std::min(x0 + block, p.width), y1 = std::min(y0 + block, p.height), count = (x1 - x0) * (y1 - y0);
            int sum[4] = {}, there = 0;
            const auto at = [&](int x, int y) { return &p.rgba[(size_t(y) * size_t(p.width) + size_t(x)) * 4]; };
            for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) { const uint8_t* c = at(x, y); there += c[3] > 0; for (int k = 0; k < 4; ++k) sum[k] += c[k]; }
            if (!there) continue;
            // Mostly empty: gone. Else the colour is the same all over, but nothing appears where nothing was.
            const bool gone = sum[3] * 2 < count * 255 && there < count;
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    uint8_t* c = at(x, y);
                    if (gone) { std::memset(c, 0, 4); continue; }
                    if (!c[3]) continue;
                    if (there < count) c[3] = 255;   // the edge of a figure: hard
                    else c[3] = uint8_t(sum[3] / count);
                    for (int k = 0; k < 3; ++k) c[k] = uint8_t(std::min<int>(c[3], sum[3] ? sum[k] * c[3] / sum[3] : 0));
                }
        }
}

void comic(Image& p) {
    const Image from = p;
    const auto light = [&](int x, int y) {
        x = std::clamp(x, 0, from.width - 1); y = std::clamp(y, 0, from.height - 1);
        const uint8_t* c = &from.rgba[(size_t(y) * size_t(from.width) + size_t(x)) * 4];
        // Empty counts as white, so that a figure gets its line all around, on the inside.
        return (float(c[0]) * 0.299f + float(c[1]) * 0.587f + float(c[2]) * 0.114f + float(255 - c[3]) * 1.3f) / 255;
    };
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x) {
            uint8_t* c = &p.rgba[(size_t(y) * size_t(p.width) + size_t(x)) * 4];
            if (!c[3]) continue;
            const float ex = (light(x + 1, y - 1) + 2 * light(x + 1, y) + light(x + 1, y + 1) - light(x - 1, y - 1) - 2 * light(x - 1, y) - light(x - 1, y + 1)) / 4;
            const float ey = (light(x - 1, y + 1) + 2 * light(x, y + 1) + light(x + 1, y + 1) - light(x - 1, y - 1) - 2 * light(x, y - 1) - light(x + 1, y - 1)) / 4;
            const float edge = std::clamp((std::sqrt(ex * ex + ey * ey) - 0.18f) / 0.3f, 0.f, 1.f), a = float(c[3]);
            const Colour in{float(c[0]) / a, float(c[1]) / a, float(c[2]) / a};
            const float v = grey(in), steps = v * 5, shade = (std::floor(steps) + std::clamp((steps - std::floor(steps) - 0.3f) / 0.4f, 0.f, 1.f)) / 5;
            for (size_t k = 0; k < 3; ++k) c[k] = uint8_t(std::lround(std::clamp(shade + (in[k] - v) * 1.35f, 0.f, 1.f) * (1 - edge) * a));
        }
}
} // namespace

void remix(Image& p, Remix how) {
    if (p.width <= 0 || p.height <= 0 || p.rgba.size() < size_t(p.width) * size_t(p.height) * 4) return;
    switch (how) {
        case Remix::Night: eachPixel(p, night); break;
        case Remix::Grey: eachPixel(p, [](const Colour& c) { const float y = grey(c); return Colour{y, y, y}; }); break;
        case Remix::OtherColours: eachPixel(p, other); break;
        case Remix::Comic: comic(p); break;
        case Remix::BigPixels: bigPixels(p); break;
    }
}

} // namespace Hydrogen::Graphics
