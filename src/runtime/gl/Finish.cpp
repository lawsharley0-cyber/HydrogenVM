// The maths of "Sharper 2D" and the looks, on the processor and as shaders. See Finish.hpp.
//
// `enlarge` and `sharpen` (and enlargeShader, and sharpen in lookShader) are EASU and RCAS from AMD FidelityFX FSR 1,
// rewritten for OpenGL ES 2 and for C++:
//
//   Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
//   rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
//   persons to whom the Software is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
//   Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
//   WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
//   COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
//   OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
//
// The matrices for colour-blind players are those of Machado, Oliveira and Fernandes (2009) for a missing kind of cone;
// what such an eye can't tell apart is moved to colours that it can (Fidaner, Lin and Ozguven, 2005).
#include "runtime/gl/Finish.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace Hydrogen::Runtime {
namespace {

struct Rgb { float r = 0, g = 0, b = 0; };
Rgb operator+(Rgb a, Rgb b) { return {a.r + b.r, a.g + b.g, a.b + b.b}; }
Rgb operator-(Rgb a, Rgb b) { return {a.r - b.r, a.g - b.g, a.b - b.b}; }
Rgb operator*(Rgb a, float k) { return {a.r * k, a.g * k, a.b * k}; }
Rgb lower(Rgb a, Rgb b) { return {std::min(a.r, b.r), std::min(a.g, b.g), std::min(a.b, b.b)}; }
Rgb upper(Rgb a, Rgb b) { return {std::max(a.r, b.r), std::max(a.g, b.g), std::max(a.b, b.b)}; }
Rgb clamped(Rgb a) { return {std::clamp(a.r, 0.f, 1.f), std::clamp(a.g, 0.f, 1.f), std::clamp(a.b, 0.f, 1.f)}; }
float luma2(Rgb c) { return c.r * 0.5f + c.b * 0.5f + c.g; }                 // twice the brightness, roughly: FSR's own
float grey(Rgb c) { return c.r * 0.299f + c.g * 0.587f + c.b * 0.114f; }

// A picture in memory, whose edge goes on for ever.
struct View {
    const Pixels& p;
    Rgb at(int x, int y) const {
        x = std::clamp(x, 0, p.width - 1);
        y = std::clamp(y, 0, p.height - 1);
        const uint8_t* c = p.rgba.data() + (size_t(y) * size_t(p.width) + size_t(x)) * 4;
        return {float(c[0]) / 255, float(c[1]) / 255, float(c[2]) / 255};
    }
    // Between the pixels, as a texture unit with a linear filter reads it; x and y in pixels, 0.5 is the first one's middle.
    Rgb between(float x, float y) const {
        x -= 0.5f; y -= 0.5f;
        const float fx = std::floor(x), fy = std::floor(y), tx = x - fx, ty = y - fy;
        const int ix = int(fx), iy = int(fy);
        return (at(ix, iy) * (1 - tx) + at(ix + 1, iy) * tx) * (1 - ty) + (at(ix, iy + 1) * (1 - tx) + at(ix + 1, iy + 1) * tx) * ty;
    }
};
uint8_t byte(float v) { return uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)); }

// ---- FSR 1: EASU, which finds the direction of an edge and enlarges along it, not across.
struct Edge { float x = 0, y = 0, length = 0; };
void feel(Edge& e, float w, float a, float b, float c, float d, float n) {   //   a      Which way it gets brighter around c.
    const auto axis = [w, &e](float before, float middle, float after) {     // b c d
        const float dir = after - before;                                    //   n
        float len = std::max(std::fabs(after - middle), std::fabs(middle - before));
        len = len > 0 ? std::min(std::fabs(dir) / len, 1.f) : 0;
        e.length += len * len * w;
        return dir * w;
    };
    e.x += axis(b, c, d);
    e.y += axis(a, c, n);
}

Rgb enlarge(const View& v, float x, float y) {   // x, y: a place in the small picture, 0 is the first pixel's middle
    const float fx = std::floor(x), fy = std::floor(y), px = x - fx, py = y - fy;
    const int ix = int(fx), iy = int(fy);
    // The 12 pixels around it:    b c
    //                           e f g h
    //                           i j k l
    //                             n o
    constexpr int kAt[12][2] = {{0, -1}, {1, -1}, {-1, 1}, {0, 1}, {0, 0}, {-1, 0}, {1, 1}, {2, 1}, {2, 0}, {1, 0}, {1, 2}, {0, 2}};
    enum { b, c, i, j, f, e, k, l, h, g, o, n };
    Rgb t[12];
    float lum[12];
    for (int s = 0; s < 12; ++s) { t[s] = v.at(ix + kAt[s][0], iy + kAt[s][1]); lum[s] = luma2(t[s]); }
    Edge edge;
    feel(edge, (1 - px) * (1 - py), lum[b], lum[e], lum[f], lum[g], lum[j]);
    feel(edge, px * (1 - py), lum[c], lum[f], lum[g], lum[h], lum[k]);
    feel(edge, (1 - px) * py, lum[f], lum[i], lum[j], lum[k], lum[n]);
    feel(edge, px * py, lum[g], lum[j], lum[k], lum[l], lum[o]);
    const float d2 = edge.x * edge.x + edge.y * edge.y;
    const bool flat = d2 < 1.f / 32768;
    const float r = flat ? 1 : 1 / std::sqrt(d2), dx = (flat ? 1 : edge.x) * r, dy = edge.y * r;
    float len = edge.length * 0.5f;
    len *= len;
    const float stretch = (dx * dx + dy * dy) / std::max(std::fabs(dx), std::fabs(dy));
    const float lenX = 1 + (stretch - 1) * len, lenY = 1 - 0.5f * len, lob = 0.5f + (0.21f - 0.5f) * len, clip = 1 / lob;
    Rgb sum;
    float weight = 0;
    for (int s = 0; s < 12; ++s) {
        const float ox = float(kAt[s][0]) - px, oy = float(kAt[s][1]) - py;
        const float vx = (ox * dx + oy * dy) * lenX, vy = (oy * dx - ox * dy) * lenY, q = std::min(vx * vx + vy * vy, clip);
        float wb = 0.4f * q - 1, wa = lob * q - 1;
        wb *= wb; wa *= wa;
        const float w = (25.f / 16 * wb - 9.f / 16) * wa;
        sum = sum + t[s] * w;
        weight += w;
    }
    return lower(upper(upper(t[f], t[g]), upper(t[j], t[k])), upper(lower(lower(t[f], t[g]), lower(t[j], t[k])), sum * (1 / weight)));
}

// ---- FSR 1: RCAS, which sharpens as far as nothing has to be cut off at black or white.
constexpr float kSharpness = 0.87f;
Rgb sharpen(Rgb b, Rgb d, Rgb e, Rgb f, Rgb h) {
    const Rgb low = lower(lower(b, d), lower(f, h)), top = upper(upper(b, d), upper(f, h));
    const auto lobe = [](float lo, float hi, float mid) {
        const float down = hi > 0 ? -std::min(lo, mid) / (4 * hi) : 0, up = lo < 1 ? (1 - std::max(hi, mid)) / (4 * lo - 4) : 0;
        return std::max(down, up);
    };
    const float most = std::max({lobe(low.r, top.r, e.r), lobe(low.g, top.g, e.g), lobe(low.b, top.b, e.b)});
    const float k = std::max(-0.1875f, std::min(most, 0.f)) * kSharpness;
    return ((b + d + f + h) * k + e) * (1 / (4 * k + 1));
}

// ---- The looks.
Rgb vivid(Rgb c) {
    const float y = grey(c);
    c = clamped(Rgb{y, y, y} + (c - Rgb{y, y, y}) * 1.35f);
    const auto curve = [](float v) { return v + (v * v * (3 - 2 * v) - v) * 0.3f; };   // a little more contrast
    return {curve(c.r), curve(c.g), curve(c.b)};
}

using Matrix = std::array<float, 9>;
constexpr Matrix kProtan{0.152286f, 1.052583f, -0.204868f, 0.114503f, 0.786281f, 0.099216f, -0.003882f, -0.048116f, 1.051998f};
constexpr Matrix kDeutan{0.367322f, 0.860646f, -0.227968f, 0.280085f, 0.672501f, 0.047413f, -0.011820f, 0.042940f, 0.968881f};
constexpr Matrix kTritan{1.255528f, -0.076749f, -0.178779f, -0.078411f, 0.930809f, 0.147602f, 0.004733f, 0.691367f, 0.303900f};
Rgb times(const Matrix& m, Rgb c) {
    return {m[0] * c.r + m[1] * c.g + m[2] * c.b, m[3] * c.r + m[4] * c.g + m[5] * c.b, m[6] * c.r + m[7] * c.g + m[8] * c.b};
}
const Matrix* cones(Look look) { return look == Look::Protan ? &kProtan : look == Look::Deutan ? &kDeutan : look == Look::Tritan ? &kTritan : nullptr; }
Rgb linear(Rgb c) { return {std::pow(c.r, 2.2f), std::pow(c.g, 2.2f), std::pow(c.b, 2.2f)}; }
Rgb display(Rgb c) { constexpr float k = 1 / 2.2f; return {std::pow(c.r, k), std::pow(c.g, k), std::pow(c.b, k)}; }
Rgb tellApart(Rgb c, Look look) {
    const Rgb light = linear(c), lost = light - clamped(times(*cones(look), light));
    const Rgb moved = look == Look::Tritan ? Rgb{lost.b * 0.7f, lost.b * 0.7f, 0} : Rgb{0, lost.r * 0.7f, lost.r * 0.7f};
    return display(clamped(light + moved));
}

Rgb coloured(Rgb c, Look look) { return look == Look::Vivid ? vivid(c) : cones(look) ? tellApart(c, look) : c; }

float smooth(float from, float to, float v) { v = std::clamp((v - from) / (to - from), 0.f, 1.f); return v * v * (3 - 2 * v); }

// `line`: how far down the player's screen, in lines; `u`, `v`: -1...1 from edge to edge.
Rgb television(Rgb left, Rgb mid, Rgb right, float line, float u, float v) {
    const float beam = 2 * (line - std::floor(line)) - 1;
    const float light = (1.18f - 0.42f * beam * beam) * (1 - 0.16f * (u * u * u * u + v * v * v * v));
    return clamped((left * 0.25f + mid * 0.5f + right * 0.25f) * light);
}

Rgb drawn(Rgb mid, float edgeX, float edgeY) {   // comic: few shades, and ink where the brightness jumps
    const float y = grey(mid), steps = y * 5, base = std::floor(steps), shade = (base + smooth(0.3f, 0.7f, steps - base)) / 5;
    const Rgb flat = clamped((Rgb{shade, shade, shade} + (mid - Rgb{y, y, y}) * 1.35f));
    return flat * (1 - smooth(0.12f, 0.42f, std::sqrt(edgeX * edgeX + edgeY * edgeY)));
}

} // namespace

Look lookNamed(const std::string& name) {
    static constexpr const char* kNames[] = {"none", "vivid", "old-tv", "comic", "protan", "deutan", "tritan"};
    for (size_t i = 0; i < std::size(kNames); ++i) if (name == kNames[i]) return Look(i);
    return Look::None;
}

int finishFactor(int width, int height, int displayShort) {
    const int side = std::min(width, height), top = std::max(width, height);
    if (side <= 0 || displayShort <= 0) return 1;
    // One more than needed is shrunk by the display; one less would be stretched, and soft again.
    return std::clamp((displayShort + side - 1) / side, 1, std::max(1, std::min(4, 4096 / top)));
}

int upFor(const float unit[6], int interfaceOrientation) {
    // Up for the player on the portrait screen, y down; then back through the drawable's place on it.
    const float ux = interfaceOrientation == 3 ? 1.f : interfaceOrientation == 4 ? -1.f : 0.f;
    const float uy = ux != 0 ? 0.f : interfaceOrientation == 2 ? 1.f : -1.f;
    const float det = unit[0] * unit[3] - unit[1] * unit[2];
    if (!(std::fabs(det) > 1e-12f)) return 0;
    // Each side by itself, as a drawable's pixels aren't square on a screen that is measured from 0 to 1.
    const float x = (ux * unit[3] - uy * unit[2]) / det, y = (uy * unit[0] - ux * unit[1]) / det;
    return std::fabs(x) > std::fabs(y) ? (x > 0 ? 1 : 3) : y > 0 ? 2 : 0;
}

FinishNumbers finishNumbers(int outWidth, int outHeight) {
    const float side = float(std::min(outWidth, outHeight));
    return {std::max(3.f, std::round(side / 270)), std::max(1.f, std::round(side / 320))};   // a television has about 240 lines
}

Pixels finishPicture(const Pixels& game, Finish finish, int factor, int up) {
    if (game.empty() || factor < 1) return {};
    Pixels large;
    large.width = game.width * factor; large.height = game.height * factor; large.bottomUp = game.bottomUp;
    large.rgba.resize(size_t(large.width) * size_t(large.height) * 4);
    const auto fill = [](Pixels& to, const auto& colour) {
        for (int y = 0; y < to.height; ++y)
            for (int x = 0; x < to.width; ++x) {
                const Rgb c = colour(x, y);
                uint8_t* out = to.rgba.data() + (size_t(y) * size_t(to.width) + size_t(x)) * 4;
                out[0] = byte(c.r); out[1] = byte(c.g); out[2] = byte(c.b); out[3] = 255;
            }
    };
    const View small{game};
    const float ratio = 1 / float(factor);
    fill(large, [&](int x, int y) {
        const float sx = (float(x) + 0.5f) * ratio, sy = (float(y) + 0.5f) * ratio;
        return factor == 1 ? small.at(x, y) : finish.sharp ? enlarge(small, sx - 0.5f, sy - 0.5f) : small.between(sx, sy);
    });
    if (!finish.any()) return large;

    Pixels out = large;
    const View v{large};
    const FinishNumbers n = finishNumbers(large.width, large.height);
    // One pixel to the player's right, and one up, in the order of the rows in memory.
    constexpr int kTurn[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};   // up, for a picture whose first row is its top
    const int ux = kTurn[up & 3][0], uy = game.bottomUp ? -kTurn[up & 3][1] : kTurn[up & 3][1];
    const int rx = kTurn[(up + 1) & 3][0], ry = game.bottomUp ? -kTurn[(up + 1) & 3][1] : kTurn[(up + 1) & 3][1];
    const auto one = [&](int x, int y) {
        const Rgb mid = v.at(x, y);
        return finish.sharp ? sharpen(v.at(x, y - 1), v.at(x - 1, y), mid, v.at(x + 1, y), v.at(x, y + 1)) : mid;
    };
    fill(out, [&](int x, int y) -> Rgb {
        if (finish.look == Look::OldTv) {
            const float u = (float(x) + 0.5f) / float(large.width) * 2 - 1, w = (float(y) + 0.5f) / float(large.height) * 2 - 1;
            // Down the player's screen, from its top.
            const float down = ux ? (ux > 0 ? float(large.width) - float(x) - 0.5f : float(x) + 0.5f)
                                  : (uy > 0 ? float(large.height) - float(y) - 0.5f : float(y) + 0.5f);
            const float side = std::floor(n.period / 2);
            return television(v.at(x - int(side) * rx, y - int(side) * ry), one(x, y), v.at(x + int(side) * rx, y + int(side) * ry), down / n.period, u, w);
        }
        if (finish.look == Look::Comic) {
            const int d = int(n.reach);
            const auto l = [&](int dx, int dy) { return grey(v.at(x + dx * d, y + dy * d)); };
            const float a = l(-1, -1), b = l(0, -1), c = l(1, -1), e = l(-1, 0), f = l(1, 0), g = l(-1, 1), h = l(0, 1), i = l(1, 1);
            return drawn(one(x, y), (c + 2 * f + i - a - 2 * e - g) / 4, (g + 2 * h + i - a - 2 * b - c) / 4);
        }
        return coloured(one(x, y), finish.look);
    });
    return out;
}

void finishColours(uint8_t* rgba, size_t pixels, Look look) {
    if (look == Look::None || !Finish{look}.colourOnly()) return;
    // The colours that were worked out lately, by a hash of the pixel: a game uses the same few again and again. An entry
    // for 0 is never asked for, as a pixel without alpha is left alone.
    struct Known { uint32_t from = 0, to = 0; };
    thread_local std::vector<Known> known;
    thread_local Look knownFor = Look::None;
    if (knownFor != look) { known.assign(1u << 16, {}); knownFor = look; }
    for (size_t i = 0; i < pixels; ++i, rgba += 4) {
        const uint8_t a = rgba[3];
        if (!a) continue;
        const uint32_t key = uint32_t(rgba[0]) | uint32_t(rgba[1]) << 8 | uint32_t(rgba[2]) << 16 | uint32_t(a) << 24;
        Known& k = known[(key * 2654435761u) >> 16];
        if (k.from != key) {
            const float full = float(a);
            const Rgb c = coloured(clamped({float(rgba[0]) / full, float(rgba[1]) / full, float(rgba[2]) / full}), look);
            k = {key, uint32_t(std::lround(c.r * full)) | uint32_t(std::lround(c.g * full)) << 8 | uint32_t(std::lround(c.b * full)) << 16};
        }
        rgba[0] = uint8_t(k.to); rgba[1] = uint8_t(k.to >> 8); rgba[2] = uint8_t(k.to >> 16);
    }
}

// ---- The same as shaders. `at(x, y)` is a pixel of the target's size, however large the texture is.
std::string enlargeShader() {
    return R"(#version 100
precision highp float;
uniform sampler2D game;
uniform vec2 texel, ratio;
vec2 dir;
float len;
void axis(float w, float before, float middle, float after, inout float total) {
    float d = after - before, l = max(abs(after - middle), abs(middle - before));
    l = l > 0.0 ? min(abs(d) / l, 1.0) : 0.0;
    len += l * l * w;
    total += d * w;
}
void feel(float w, float a, float b, float c, float d, float n) { axis(w, b, c, d, dir.x); axis(w, a, c, n, dir.y); }
vec3 at(vec2 p) { return texture2D(game, (p + 0.5) * texel).rgb; }
float luma(vec3 c) { return c.r * 0.5 + c.b * 0.5 + c.g; }
vec3 sum;
float weight, lob, clip;
vec2 size;
void tap(vec2 o, vec3 c) {
    vec2 v = vec2(dot(o, dir), o.y * dir.x - o.x * dir.y) * size;
    float q = min(dot(v, v), clip), wb = 0.4 * q - 1.0, wa = lob * q - 1.0;
    float w = (25.0 / 16.0 * wb * wb - 9.0 / 16.0) * wa * wa;
    sum += c * w;
    weight += w;
}
void main() {
    vec2 place = gl_FragCoord.xy * ratio - 0.5, i0 = floor(place), p = place - i0;
    vec3 b = at(i0 + vec2(0, -1)), c = at(i0 + vec2(1, -1)), i = at(i0 + vec2(-1, 1)), j = at(i0 + vec2(0, 1));
    vec3 f = at(i0), e = at(i0 + vec2(-1, 0)), k = at(i0 + vec2(1, 1)), l = at(i0 + vec2(2, 1));
    vec3 h = at(i0 + vec2(2, 0)), g = at(i0 + vec2(1, 0)), o = at(i0 + vec2(1, 2)), n = at(i0 + vec2(0, 2));
    float bl = luma(b), cl = luma(c), il = luma(i), jl = luma(j), fl = luma(f), el = luma(e);
    float kl = luma(k), ll = luma(l), hl = luma(h), gl = luma(g), ol = luma(o), nl = luma(n);
    dir = vec2(0.0);
    len = 0.0;
    feel((1.0 - p.x) * (1.0 - p.y), bl, el, fl, gl, jl);
    feel(p.x * (1.0 - p.y), cl, fl, gl, hl, kl);
    feel((1.0 - p.x) * p.y, fl, il, jl, kl, nl);
    feel(p.x * p.y, gl, jl, kl, ll, ol);
    float d2 = dot(dir, dir);
    bool even = d2 < 1.0 / 32768.0;
    if (even) dir.x = 1.0;
    dir *= even ? 1.0 : 1.0 / sqrt(d2);
    len *= 0.5;
    len *= len;
    float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
    size = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    lob = 0.5 + (0.21 - 0.5) * len;
    clip = 1.0 / lob;
    sum = vec3(0.0);
    weight = 0.0;
    tap(vec2(0, -1) - p, b); tap(vec2(1, -1) - p, c); tap(vec2(-1, 1) - p, i); tap(vec2(0, 1) - p, j);
    tap(-p, f); tap(vec2(-1, 0) - p, e); tap(vec2(1, 1) - p, k); tap(vec2(2, 1) - p, l);
    tap(vec2(2, 0) - p, h); tap(vec2(1, 0) - p, g); tap(vec2(1, 2) - p, o); tap(vec2(0, 2) - p, n);
    gl_FragColor = vec4(min(max(max(f, g), max(j, k)), max(min(min(f, g), min(j, k)), sum / weight)), 1.0);
}
)";
}

std::string lookShader(Finish finish) {
    std::string s = R"(#version 100
precision highp float;
uniform sampler2D game;
uniform vec2 pixel;            // 1 / the target's size
uniform float period, reach;
uniform vec2 up;               // the player's, in the target
vec3 at(vec2 o) { return texture2D(game, (gl_FragCoord.xy + o) * pixel).rgb; }
float grey(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
)";
    s += finish.sharp ? R"(
float lobe(float lo, float hi, float mid) {
    return max(hi > 0.0 ? -min(lo, mid) / (4.0 * hi) : 0.0, lo < 1.0 ? (1.0 - max(hi, mid)) / (4.0 * lo - 4.0) : 0.0);
}
vec3 one() {
    vec3 b = at(vec2(0, -1)), d = at(vec2(-1, 0)), e = at(vec2(0, 0)), f = at(vec2(1, 0)), h = at(vec2(0, 1));
    vec3 lo = min(min(b, d), min(f, h)), hi = max(max(b, d), max(f, h));
    float k = max(-0.1875, min(max(max(lobe(lo.r, hi.r, e.r), lobe(lo.g, hi.g, e.g)), lobe(lo.b, hi.b, e.b)), 0.0)) * 0.87;
    return ((b + d + f + h) * k + e) / (4.0 * k + 1.0);
}
)" : R"(
vec3 one() { return at(vec2(0, 0)); }
)";
    if (const Matrix* m = cones(finish.look)) {
        s += "const mat3 cones = mat3(";
        for (int column = 0; column < 3; ++column)
            for (int row = 0; row < 3; ++row) s += (column || row ? ", " : "") + std::to_string((*m)[size_t(row * 3 + column)]);
        s += R"();
vec3 look(vec3 c) {
    vec3 light = pow(clamp(c, 0.0, 1.0), vec3(2.2)), lost = light - clamp(cones * light, 0.0, 1.0);
    return pow(clamp(light + MOVED * 0.7, 0.0, 1.0), vec3(1.0 / 2.2));
}
)";
        const std::string moved = finish.look == Look::Tritan ? "vec3(lost.b, lost.b, 0.0)" : "vec3(0.0, lost.r, lost.r)";
        s.replace(s.find("MOVED"), 5, moved);
    } else if (finish.look == Look::Vivid) {
        s += R"(
vec3 look(vec3 c) {
    float y = grey(c);
    c = clamp(y + (c - y) * 1.35, 0.0, 1.0);
    return c + (c * c * (3.0 - 2.0 * c) - c) * 0.3;
}
)";
    } else if (finish.look == Look::OldTv) {
        s += R"(
vec3 look(vec3 c) {
    vec2 side = vec2(up.y, -up.x) * floor(period / 2.0), at0 = gl_FragCoord.xy;
    float line = (dot(max(up, 0.0), 1.0 / pixel) - dot(up, at0)) / period, beam = 2.0 * fract(line) - 1.0;
    vec2 e = at0 * pixel * 2.0 - 1.0;
    e *= e;
    e *= e;
    float light = (1.18 - 0.42 * beam * beam) * (1.0 - 0.16 * (e.x + e.y));
    return (at(-side) * 0.25 + c * 0.5 + at(side) * 0.25) * light;
}
)";
    } else if (finish.look == Look::Comic) {
        s += R"(
float g(float x, float y) { return grey(at(vec2(x, y) * reach)); }
vec3 look(vec3 c) {
    float nw = g(-1.0, -1.0), n = g(0.0, -1.0), ne = g(1.0, -1.0), w = g(-1.0, 0.0), e = g(1.0, 0.0), sw = g(-1.0, 1.0), s = g(0.0, 1.0), se = g(1.0, 1.0);
    vec2 edge = vec2(ne + 2.0 * e + se - nw - 2.0 * w - sw, sw + 2.0 * s + se - nw - 2.0 * n - ne) / 4.0;
    float y = grey(c), steps = y * 5.0, shade = (floor(steps) + smoothstep(0.3, 0.7, fract(steps))) / 5.0;
    return clamp(shade + (c - y) * 1.35, 0.0, 1.0) * (1.0 - smoothstep(0.12, 0.42, length(edge)));
}
)";
    } else {
        s += "\nvec3 look(vec3 c) { return c; }\n";
    }
    return s + "void main() { gl_FragColor = vec4(look(one()), 1.0); }\n";
}

} // namespace Hydrogen::Runtime
