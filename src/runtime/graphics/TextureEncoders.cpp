// Writes the compressed textures that games of that time ship: ETC1 (which ETC2 readers take too), ETC2 with alpha, DXT and
// PVRTC1. For pictures that a player changes, one at a time: good to look at, not the best that a slow tool could do.
//
// The bit layouts are the ones that TextureCodecs.cpp and Pvrtc.cpp read; the tests write, read and compare.
#include "runtime/graphics/TextureCodecs.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <cmath>
#include <cstring>

namespace Hydrogen::Graphics {
namespace {

using Pixel = std::array<int, 4>;
using Block = std::array<Pixel, 16>;   // row by row

int within(int v, int most) { return std::clamp(v, 0, most); }
int squared(int v) { return v * v; }
int apart(const Pixel& a, const Pixel& b) { return squared(a[0] - b[0]) + squared(a[1] - b[1]) + squared(a[2] - b[2]); }

// ---- ETC1: two halves of a block, each a colour that is made lighter and darker.
constexpr int kLighter[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};

struct Half { int table = 0, error = INT_MAX; uint32_t high = 0, low = 0; };   // which step each pixel takes, as two rows of bits
Half half(const Block& block, bool flip, int which, const Pixel& colour) {
    Half best;
    for (int table = 0; table < 8; ++table) {
        Half now{table, 0, 0, 0};
        for (int i = 0; i < 16 && now.error < best.error; ++i) {
            const int x = i % 4, y = i / 4;
            if ((flip ? y / 2 : x / 2) != which) continue;
            int least = INT_MAX, step = 0;
            for (int s = 0; s < 4; ++s) {
                const int by = (s & 2 ? -1 : 1) * kLighter[table][s & 1];
                const int error = apart(block[size_t(i)], {within(colour[0] + by, 255), within(colour[1] + by, 255), within(colour[2] + by, 255), 0});
                if (error < least) { least = error; step = s; }
            }
            now.error += least;
            now.high |= uint32_t(step >> 1) << (x * 4 + y);
            now.low |= uint32_t(step & 1) << (x * 4 + y);
        }
        if (now.error < best.error) best = now;
    }
    return best;
}

uint64_t etc1(const Block& block) {
    uint64_t best = 0;
    int least = INT_MAX;
    for (const bool flip : {false, true}) {
        std::array<Pixel, 2> mean{};
        for (int i = 0; i < 16; ++i) for (int c = 0; c < 3; ++c) mean[size_t(flip ? i / 8 : i % 4 / 2)][size_t(c)] += block[size_t(i)][size_t(c)];
        // Five bits for a colour when the two halves are near each other, four when they are not.
        std::array<Pixel, 2> five{}, four{};
        bool near = true;
        for (size_t c = 0; c < 3; ++c) {
            for (size_t h = 0; h < 2; ++h) { five[h][c] = (mean[h][c] * 31 + 1020) / 2040; four[h][c] = (mean[h][c] * 15 + 1020) / 2040; }
            near = near && five[1][c] - five[0][c] >= -4 && five[1][c] - five[0][c] <= 3;
        }
        std::array<Half, 2> halves;
        for (size_t h = 0; h < 2; ++h) {
            Pixel colour{};
            for (size_t c = 0; c < 3; ++c) colour[c] = near ? five[h][c] << 3 | five[h][c] >> 2 : four[h][c] * 17;
            halves[h] = half(block, flip, int(h), colour);
        }
        const int error = halves[0].error + halves[1].error;
        if (error >= least) continue;
        least = error;
        uint64_t bits = 0;
        for (size_t c = 0; c < 3; ++c) {
            const int byte = near ? five[0][c] << 3 | ((five[1][c] - five[0][c]) & 7) : four[0][c] << 4 | four[1][c];
            bits |= uint64_t(byte) << (56 - 8 * c);
        }
        bits |= uint64_t(halves[0].table) << 37 | uint64_t(halves[1].table) << 34 | uint64_t(near) << 33 | uint64_t(flip) << 32;
        bits |= uint64_t(halves[0].high | halves[1].high) << 16 | (halves[0].low | halves[1].low);
        best = bits;
    }
    return best;
}

// ---- ETC2's alpha: a middle and eight steps around it, taken a number of times.
constexpr int kAlphaSteps[16][4] = {{3, 6, 9, 15}, {3, 7, 10, 13}, {2, 5, 8, 13}, {2, 4, 6, 13}, {3, 6, 8, 12}, {3, 7, 9, 11}, {4, 7, 8, 11}, {3, 5, 8, 11},
                                    {2, 6, 8, 10}, {2, 5, 8, 10}, {2, 4, 8, 10}, {2, 5, 7, 10}, {3, 4, 7, 10}, {1, 2, 3, 10}, {4, 6, 8, 9}, {3, 5, 7, 9}};

uint64_t eacAlpha(const Block& block) {
    int low = 255, high = 0;
    for (const Pixel& p : block) { low = std::min(low, p[3]); high = std::max(high, p[3]); }
    if (low == high) return uint64_t(low) << 56 | uint64_t(0x1D) << 48 | 0x924924924924ull;   // the one step that is 0
    uint64_t best = 0;
    int least = INT_MAX;
    for (int table = 0; table < 16; ++table) {
        const int* steps = kAlphaSteps[table];
        const int times = std::clamp((high - low + steps[3]) / (2 * steps[3]), 1, 15);
        for (int many = std::max(1, times - 1); many <= std::min(15, times + 1); ++many) {
            const int middle = within((low + high) / 2, 255);
            uint64_t bits = 0;
            int error = 0;
            for (int i = 0; i < 16 && error < least; ++i) {
                const int alpha = block[size_t(i % 4 * 4 + i / 4)][3];   // column by column
                int near = INT_MAX, take = 0;
                for (int s = 0; s < 8; ++s) {
                    const int value = within(middle + many * (s < 4 ? -steps[s] : steps[s - 4] - 1), 255);
                    if (squared(value - alpha) < near) { near = squared(value - alpha); take = s; }
                }
                error += near;
                bits |= uint64_t(take) << (45 - 3 * i);
            }
            if (error < least) { least = error; best = uint64_t(middle) << 56 | uint64_t(many) << 52 | uint64_t(table) << 48 | bits; }
        }
    }
    return best;
}

// ---- DXT: two colours with the steps between them.
int pack565(const Pixel& p) { return (p[0] * 31 + 127) / 255 << 11 | (p[1] * 63 + 127) / 255 << 5 | (p[2] * 31 + 127) / 255; }
Pixel unpack565(int v) {
    const int r = v >> 11, g = v >> 5 & 63, b = v & 31;
    return {r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2, 255};
}

uint64_t dxtColours(const Block& block, bool holes) {
    // The two pixels that are furthest apart are the ends; then the ends that fit the steps best.
    const auto solid = [&](size_t i) { return !holes || block[i][3] >= 128; };
    bool hasHoles = false;
    std::array<double, 3> mean{}, axis{};
    int count = 0;
    for (size_t i = 0; i < 16; ++i) {
        if (!solid(i)) { hasHoles = true; continue; }
        ++count;
        for (size_t c = 0; c < 3; ++c) mean[c] += block[i][c];
    }
    if (!count) return 0xFFFFFFFFull << 32;   // both ends 0, so the last step is a hole
    for (double& m : mean) m /= count;
    std::array<std::array<double, 3>, 3> spread{};
    for (size_t i = 0; i < 16; ++i) if (solid(i)) for (size_t a = 0; a < 3; ++a) for (size_t b = 0; b < 3; ++b) spread[a][b] += (block[i][a] - mean[a]) * (block[i][b] - mean[b]);
    axis = {1, 1.1, 0.9};
    for (int round = 0; round < 6; ++round) {
        std::array<double, 3> next{};
        double most = 0;
        for (size_t a = 0; a < 3; ++a) { for (size_t b = 0; b < 3; ++b) next[a] += spread[a][b] * axis[b]; most = std::max(most, std::abs(next[a])); }
        if (most < 1e-9) break;
        for (size_t a = 0; a < 3; ++a) axis[a] = next[a] / most;
    }
    size_t low = 16, high = 16;
    double least = 0, most = 0;
    for (size_t i = 0; i < 16; ++i) {
        if (!solid(i)) continue;
        const double at = block[i][0] * axis[0] + block[i][1] * axis[1] + block[i][2] * axis[2];
        if (low == 16 || at < least) { low = i; least = at; }
        if (high == 16 || at > most) { high = i; most = at; }
    }
    uint64_t best = 0;
    int bestError = INT_MAX;
    Pixel ends[2] = {block[high], block[low]};
    for (int round = 0; round < 3; ++round) {
        int a = pack565(ends[0]), b = pack565(ends[1]);
        // The order of the two says whether there is a hole among the steps.
        if (hasHoles ? a > b : a < b) std::swap(a, b);
        const bool three = a <= b;
        const Pixel from = unpack565(a), to = unpack565(b);
        std::array<Pixel, 4> steps{from, to};
        for (size_t c = 0; c < 3; ++c) {
            steps[2][c] = three ? (from[c] + to[c]) / 2 : (2 * from[c] + to[c]) / 3;
            steps[3][c] = three ? 0 : (from[c] + 2 * to[c]) / 3;
        }
        uint64_t bits = uint64_t(a) | uint64_t(b) << 16;
        int error = 0;
        double aa = 0, ab = 0, bb = 0;
        std::array<double, 3> ax{}, bx{};
        for (size_t i = 0; i < 16; ++i) {
            size_t take = 3;
            if (solid(i)) {
                int near = INT_MAX;
                for (size_t s = 0; s < (three ? 3u : 4u); ++s) if (const int d = apart(block[i], steps[s]); d < near) { near = d; take = s; }
                error += near;
                const double w = take == 0 ? 1 : take == 1 ? 0 : three ? 0.5 : take == 2 ? 2.0 / 3 : 1.0 / 3;
                aa += w * w; ab += w * (1 - w); bb += (1 - w) * (1 - w);
                for (size_t c = 0; c < 3; ++c) { ax[c] += w * block[i][c]; bx[c] += (1 - w) * block[i][c]; }
            }
            bits |= uint64_t(take) << (32 + 2 * i);
        }
        if (error < bestError) { bestError = error; best = bits; }
        const double whole = aa * bb - ab * ab;
        if (whole < 1e-6) break;
        for (size_t c = 0; c < 3; ++c) {
            ends[0][c] = within(int((ax[c] * bb - bx[c] * ab) / whole + 0.5), 255);
            ends[1][c] = within(int((bx[c] * aa - ax[c] * ab) / whole + 0.5), 255);
        }
    }
    return best;
}

uint64_t dxtAlpha(const Block& block, bool explicitly) {
    uint64_t bits = 0;
    if (explicitly) {
        for (size_t i = 0; i < 16; ++i) bits |= uint64_t((block[i][3] * 15 + 127) / 255) << (4 * i);
        return bits;
    }
    int low = 255, high = 0;
    for (const Pixel& p : block) { low = std::min(low, p[3]); high = std::max(high, p[3]); }
    bits = uint64_t(high) | uint64_t(low) << 8;
    if (low == high) return bits;   // every pixel takes the first
    for (size_t i = 0; i < 16; ++i) {
        const int step = ((block[i][3] - low) * 7 + (high - low) / 2) / (high - low);   // 0: low, 7: high
        bits |= uint64_t(step == 7 ? 0 : step == 0 ? 1 : 8 - step) << (16 + 3 * i);
    }
    return bits;
}

// ---- PVRTC1: two small pictures, A and B, drawn larger and soft, and for each pixel how much of B it takes.
struct Corner { int c[4]; };   // r, g, b in 5 bits, alpha in 4, as the reader widens them

uint32_t twiddled(uint32_t x, uint32_t y, uint32_t across, uint32_t down) {
    uint32_t at = 0, shift = 0;
    for (uint32_t mask = 1; mask < std::min(across, down); mask <<= 1, ++shift) at |= (y & mask) << shift | (x & mask) << (shift + 1);
    return at | (across > down ? x >> shift : y >> shift) << (2 * shift);
}

// The bits of a colour, and what the reader makes of them.
uint32_t cornerBits(const std::array<double, 4>& v, bool isB, Corner& read) {
    const auto to = [](double value, int most) { return within(int(value * most / 255 + 0.5), most); };
    if (v[3] >= 247) {
        const int r = to(v[0], 31), g = to(v[1], 31), b = isB ? to(v[2], 31) : to(v[2], 15);
        const int wide = isB ? b : b << 1 | b >> 3;
        read = {{r, g, wide, 15}};
        return isB ? 0x80000000u | uint32_t(r) << 26 | uint32_t(g) << 21 | uint32_t(b) << 16 : 0x8000u | uint32_t(r) << 10 | uint32_t(g) << 5 | uint32_t(b) << 1;
    }
    const int a = within(int(v[3] * 7.5 / 255 + 0.5), 7), r = to(v[0], 15), g = to(v[1], 15), b = isB ? to(v[2], 15) : to(v[2], 7);
    read = {{r << 1 | r >> 3, g << 1 | g >> 3, isB ? b << 1 | b >> 3 : b << 2 | b >> 1, a << 1}};
    return isB ? uint32_t(a) << 28 | uint32_t(r) << 24 | uint32_t(g) << 20 | uint32_t(b) << 16 : uint32_t(a) << 12 | uint32_t(r) << 8 | uint32_t(g) << 4 | uint32_t(b) << 1;
}

std::vector<uint8_t> pvrtc(int width, int height, std::span<const uint8_t> rgba, bool two, bool alpha) {
    const int wide = two ? 8 : 4, high = 4;
    const int across = std::max(2, width / wide), down = std::max(2, height / high);
    if (!std::has_single_bit(unsigned(width)) || !std::has_single_bit(unsigned(height))) return {};
    const auto pixel = [&](int x, int y, int c) -> int {
        if (c == 3 && !alpha) return 255;
        return rgba[(size_t(y & (height - 1)) * size_t(width) + size_t(x & (width - 1))) * 4 + size_t(c)];
    };
    const size_t blocks = size_t(across) * size_t(down);
    std::vector<std::array<double, 4>> a(blocks), b(blocks);
    // A and B start as the ends of the line through the colours around a block.
    for (int by = 0; by < down; ++by) for (int bx = 0; bx < across; ++bx) {
        const int x0 = bx * wide - wide / 4, y0 = by * high - high / 4, x1 = x0 + wide + wide / 2, y1 = y0 + high + high / 2;
        std::array<double, 4> mean{}, axis{1, 1.1, 0.9, 1};
        const double count = double(x1 - x0) * (y1 - y0);
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) for (int c = 0; c < 4; ++c) mean[size_t(c)] += pixel(x, y, c) / count;
        std::array<std::array<double, 4>, 4> spread{};
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) for (int i = 0; i < 4; ++i) for (int k = i; k < 4; ++k)
            spread[size_t(i)][size_t(k)] += (pixel(x, y, i) - mean[size_t(i)]) * (pixel(x, y, k) - mean[size_t(k)]);
        for (size_t i = 0; i < 4; ++i) for (size_t k = 0; k < i; ++k) spread[i][k] = spread[k][i];
        bool flat = false;
        for (int round = 0; round < 6 && !flat; ++round) {
            std::array<double, 4> next{};
            double length = 0;
            for (size_t i = 0; i < 4; ++i) { for (size_t k = 0; k < 4; ++k) next[i] += spread[i][k] * axis[k]; length += next[i] * next[i]; }
            flat = length < 1e-6;
            if (!flat) for (size_t i = 0; i < 4; ++i) axis[i] = next[i] / std::sqrt(length);
        }
        double least = 0, most = 0;
        if (!flat) for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
            double at = 0;
            for (int c = 0; c < 4; ++c) at += (pixel(x, y, c) - mean[size_t(c)]) * axis[size_t(c)];
            least = std::min(least, at); most = std::max(most, at);
        }
        // The line has no direction of its own. A is the darker end everywhere, or neighbours would undo each other.
        if (axis[0] + axis[1] + axis[2] + axis[3] < 0) { std::swap(least, most); }
        const size_t i = size_t(by) * size_t(across) + size_t(bx);
        for (size_t c = 0; c < 4; ++c) {
            a[i][c] = std::clamp(mean[c] + least * axis[c], 0.0, 255.0);
            b[i][c] = std::clamp(mean[c] + most * axis[c], 0.0, 255.0);
        }
    }
    std::vector<Corner> ra(blocks), rb(blocks);
    std::vector<uint32_t> colours(blocks), steps(blocks);
    constexpr int kTake[4] = {0, 3, 5, 8};
    const int whole = wide * high;
    const auto settle = [&] {
        for (size_t i = 0; i < blocks; ++i) colours[i] = cornerBits(a[i], false, ra[i]) | cornerBits(b[i], true, rb[i]);
        std::fill(steps.begin(), steps.end(), 0u);
    };
    // For each pixel: the four blocks around it, how much each counts, and the two colours there.
    const auto each = [&](auto&& work) {
        for (int y = 0; y < height; ++y) {
            const int fy = y - high / 2, y0 = fy >> 2, wy = fy - y0 * high;
            for (int x = 0; x < width; ++x) {
                const int fx = x - wide / 2, x0 = fx >> (two ? 3 : 2), wx = fx - x0 * wide;
                const auto at = [&](int bx, int by) { return size_t(by & (down - 1)) * size_t(across) + size_t(bx & (across - 1)); };
                const std::array<size_t, 4> near{at(x0, y0), at(x0 + 1, y0), at(x0, y0 + 1), at(x0 + 1, y0 + 1)};
                const std::array<int, 4> share{(wide - wx) * (high - wy), wx * (high - wy), (wide - wx) * wy, wx * wy};
                std::array<double, 4> ca{}, cb{};
                for (size_t n = 0; n < 4; ++n) for (size_t c = 0; c < 4; ++c) {
                    const double unit = double(share[n]) / whole * 255 / (c == 3 ? 15 : 31);
                    ca[c] += ra[near[n]].c[c] * unit; cb[c] += rb[near[n]].c[c] * unit;
                }
                double top = 0, bottom = 0;
                for (size_t c = 0; c < 4; ++c) { const double d = cb[c] - ca[c]; top += (pixel(x, y, int(c)) - ca[c]) * d; bottom += d * d; }
                const double t = bottom > 1e-6 ? std::clamp(top / bottom, 0.0, 1.0) * 8 : 0;
                const int step = two ? (t >= 4 ? 3 : 0) : t < 1.5 ? 0 : t < 4 ? 1 : t < 6.5 ? 2 : 3;
                work(x, y, near, share, ca, cb, step);
            }
        }
    };
    settle();
    // Move A and B so that, with the steps that the pixels took, less is left over.
    for (int round = 0; round < 4; ++round) {
        std::vector<std::array<double, 4>> da(blocks), db(blocks);
        std::vector<double> wa(blocks), wb(blocks);
        each([&](int x, int y, const auto& near, const auto& share, const auto& ca, const auto& cb, int step) {
            const double t = kTake[step] / 8.0;
            for (size_t n = 0; n < 4; ++n) {
                const double s = double(share[n]) / whole, pa = s * (1 - t), pb = s * t;
                wa[near[n]] += pa; wb[near[n]] += pb;
                for (size_t c = 0; c < 4; ++c) {
                    const double left = pixel(x, y, int(c)) - (ca[c] + (cb[c] - ca[c]) * t);
                    da[near[n]][c] += left * pa; db[near[n]][c] += left * pb;
                }
            }
        });
        for (size_t i = 0; i < blocks; ++i) for (size_t c = 0; c < 4; ++c) {
            if (wa[i] > 1e-6) a[i][c] = std::clamp(a[i][c] + 1.4 * da[i][c] / wa[i], 0.0, 255.0);
            if (wb[i] > 1e-6) b[i][c] = std::clamp(b[i][c] + 1.4 * db[i][c] / wb[i], 0.0, 255.0);
        }
        settle();
    }
    each([&](int x, int y, const auto&, const auto&, const auto&, const auto&, int step) {
        const size_t i = size_t(y / high) * size_t(across) + size_t(x / wide);
        if (two) steps[i] |= uint32_t(step == 3) << (y % high * 8 + x % 8);
        else steps[i] |= uint32_t(step) << (2 * (y % high * 4 + x % 4));
    });
    std::vector<uint8_t> out(blocks * 8);
    for (int by = 0; by < down; ++by) for (int bx = 0; bx < across; ++bx) {
        const size_t i = size_t(by) * size_t(across) + size_t(bx);
        uint8_t* to = &out[size_t(twiddled(uint32_t(bx), uint32_t(by), uint32_t(across), uint32_t(down))) * 8];
        for (int k = 0; k < 4; ++k) { to[k] = uint8_t(steps[i] >> (8 * k)); to[4 + k] = uint8_t(colours[i] >> (8 * k)); }
    }
    return out;
}

} // namespace

std::vector<uint8_t> encodeCompressedTexture(uint32_t format, int width, int height, std::span<const uint8_t> rgba) {
    if (width <= 0 || height <= 0 || rgba.size() < size_t(width) * size_t(height) * 4) return {};
    switch (format) {
        case 0x8C00: return pvrtc(width, height, rgba, false, false);
        case 0x8C01: return pvrtc(width, height, rgba, true, false);
        case 0x8C02: return pvrtc(width, height, rgba, false, true);
        case 0x8C03: return pvrtc(width, height, rgba, true, true);
        case 0x9274: case 0x9278: case 0x83F0: case 0x83F1: case 0x83F2: case 0x83F3: break;
        default: return {};
    }
    const auto size = compressedTextureSize(format, width, height);
    if (!size) return {};
    std::vector<uint8_t> out;
    out.reserve(*size);
    const auto put = [&](uint64_t bits, bool bigEndian) { for (int i = 0; i < 8; ++i) out.push_back(uint8_t(bits >> (8 * (bigEndian ? 7 - i : i)))); };
    for (int y = 0; y < height; y += 4) for (int x = 0; x < width; x += 4) {
        Block block;
        // What sticks out over the edge is the edge again.
        for (int i = 0; i < 16; ++i) {
            const size_t at = (size_t(std::min(y + i / 4, height - 1)) * size_t(width) + size_t(std::min(x + i % 4, width - 1))) * 4;
            for (size_t c = 0; c < 4; ++c) block[size_t(i)][c] = rgba[at + c];
        }
        if (format == 0x9278) put(eacAlpha(block), true);
        if (format == 0x9274 || format == 0x9278) { put(etc1(block), true); continue; }
        if (format == 0x83F2 || format == 0x83F3) put(dxtAlpha(block, format == 0x83F2), false);
        put(dxtColours(block, format == 0x83F1), false);
    }
    return out.size() == *size ? out : std::vector<uint8_t>{};
}

} // namespace Hydrogen::Graphics
