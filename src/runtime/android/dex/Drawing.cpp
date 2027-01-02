// The native half of android.graphics. See Drawing.hpp; the numbers of modes, styles and flags are Skia's (Android 4.0.4).
#include "runtime/android/dex/Drawing.hpp"
#include "runtime/graphics/ArtFile.hpp"
#include "runtime/graphics/TrueType.hpp"

#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace Hydrogen::Runtime::Android::Dex {
namespace {
#include "runtime/android/boot/fonts.inc"

namespace G = Graphics;
constexpr float kPi = 3.14159265358979f;

[[noreturn]] void raise(const char16_t* type, std::u16string why = {}) { throw JavaException{type, 0, std::move(why)}; }
constexpr const char16_t *kNull = u"Ljava/lang/NullPointerException;", *kArgument = u"Ljava/lang/IllegalArgumentException;",
                         *kBounds = u"Ljava/lang/ArrayIndexOutOfBoundsException;";

// ------------------------------------------------------------------------------------------------- matrices ---

struct Mat {
    std::array<float, 9> v{1, 0, 0, 0, 1, 0, 0, 0, 1};
    static Mat translate(float x, float y) { return {{1, 0, x, 0, 1, y, 0, 0, 1}}; }
    static Mat scale(float x, float y) { return {{x, 0, 0, 0, y, 0, 0, 0, 1}}; }
    static Mat sinCos(float s, float c) { return {{c, -s, 0, s, c, 0, 0, 0, 1}}; }
    static Mat rotate(float degrees) {
        const float turns = std::fmod(degrees, 360.f);
        if (std::fmod(turns, 90.f) == 0) {   // exactly upright
            const int quarter = ((int(turns) / 90) + 4) % 4;
            return sinCos(quarter == 1 ? 1.f : quarter == 3 ? -1.f : 0.f, quarter == 0 ? 1.f : quarter == 2 ? -1.f : 0.f);
        }
        return sinCos(std::sin(turns * kPi / 180), std::cos(turns * kPi / 180));
    }
    static Mat skew(float x, float y) { return {{1, x, 0, y, 1, 0, 0, 0, 1}}; }
    Mat around(float px, float py) const { return translate(px, py) * *this * translate(-px, -py); }
    Mat operator*(const Mat& o) const {   // o first, then this
        Mat out;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) out.v[size_t(r * 3 + c)] = v[size_t(r * 3)] * o.v[size_t(c)] + v[size_t(r * 3 + 1)] * o.v[size_t(3 + c)] + v[size_t(r * 3 + 2)] * o.v[size_t(6 + c)];
        return out;
    }
    G::Point map(float x, float y) const {
        const float w = v[6] * x + v[7] * y + v[8], k = w && w != 1 ? 1 / w : 1;
        return {(v[0] * x + v[1] * y + v[2]) * k, (v[3] * x + v[4] * y + v[5]) * k};
    }
    G::Point map(G::Point p) const { return map(p.x, p.y); }
    std::optional<Mat> inverse() const {
        const auto& m = v;
        const double det = double(m[0]) * (double(m[4]) * m[8] - double(m[5]) * m[7]) - double(m[1]) * (double(m[3]) * m[8] - double(m[5]) * m[6]) + double(m[2]) * (double(m[3]) * m[7] - double(m[4]) * m[6]);
        if (std::fabs(det) < 1e-12) return std::nullopt;
        const auto f = [&](int a, int b, int c, int d) { return float((double(m[size_t(a)]) * m[size_t(b)] - double(m[size_t(c)]) * m[size_t(d)]) / det); };
        return Mat{{f(4, 8, 5, 7), f(2, 7, 1, 8), f(1, 5, 2, 4), f(5, 6, 3, 8), f(0, 8, 2, 6), f(2, 3, 0, 5), f(3, 7, 4, 6), f(1, 6, 0, 7), f(0, 4, 1, 3)}};
    }
    bool upright() const { return v[1] == 0 && v[3] == 0 && v[6] == 0 && v[7] == 0; }
    float size() const { return std::sqrt(std::fabs(v[0] * v[4] - v[1] * v[3])); }   // how much larger things get
    G::Path map(const G::Path& p) const {
        G::Path out = p;
        for (auto& sub : out.subpaths) for (auto& at : sub) at = map(at);
        out.current = map(p.current), out.start = map(p.start);
        return out;
    }
};

struct Box { float l = 0, t = 0, r = 0, b = 0; };
G::Rect rectOf(const Box& b) { return {b.l, b.t, b.r - b.l, b.b - b.t}; }
Box boxOf(const G::Rect& r) { return {r.x, r.y, r.x + r.w, r.y + r.h}; }

// ---------------------------------------------------------------------------------------- colours and modes ---

struct Px { float r = 0, g = 0, b = 0, a = 0; };   // premultiplied, 0 to 1
Px pxOf(uint32_t argb) {
    const float a = float(argb >> 24) / 255, k = a / 255;
    return {float(argb >> 16 & 255) * k, float(argb >> 8 & 255) * k, float(argb & 255) * k, a};
}
Px operator*(Px p, float k) { return {p.r * k, p.g * k, p.b * k, p.a * k}; }
Px operator+(Px p, Px q) { return {p.r + q.r, p.g + q.g, p.b + q.b, p.a + q.a}; }
Px mixed(Px p, Px q, float t) { return p * (1 - t) + q * t; }
uint8_t byteOf(float v) { return uint8_t(std::clamp(v, 0.f, 1.f) * 255 + .5f); }

enum Mode { Clear, Src, Dst, SrcOver, DstOver, SrcIn, DstIn, SrcOut, DstOut, SrcAtop, DstAtop, Xor, Darken, Lighten, Multiply, Screen, Add, Overlay };
Px blended(Px s, Px d, int mode) {
    const auto by = [&](auto f) { return Px{f(s.r, d.r), f(s.g, d.g), f(s.b, d.b), s.a + d.a - s.a * d.a}; };
    switch (mode) {
        case Clear: return {};
        case Src: return s;
        case Dst: return d;
        case DstOver: return d + s * (1 - d.a);
        case SrcIn: return s * d.a;
        case DstIn: return d * s.a;
        case SrcOut: return s * (1 - d.a);
        case DstOut: return d * (1 - s.a);
        case SrcAtop: return s * d.a + d * (1 - s.a);
        case DstAtop: return d * s.a + s * (1 - d.a);
        case Xor: return s * (1 - d.a) + d * (1 - s.a);
        case Darken: return by([&](float a, float b) { return a * (1 - d.a) + b * (1 - s.a) + std::min(a * d.a, b * s.a); });
        case Lighten: return by([&](float a, float b) { return a * (1 - d.a) + b * (1 - s.a) + std::max(a * d.a, b * s.a); });
        case Multiply: return {s.r * d.r, s.g * d.g, s.b * d.b, s.a * d.a};
        case Screen: return by([&](float a, float b) { return a + b - a * b; });
        case Add: return {std::min(1.f, s.r + d.r), std::min(1.f, s.g + d.g), std::min(1.f, s.b + d.b), std::min(1.f, s.a + d.a)};
        case Overlay: return by([&](float a, float b) { return a * (1 - d.a) + b * (1 - s.a) + (2 * b <= d.a ? 2 * a * b : s.a * d.a - 2 * (d.a - b) * (s.a - a)); });
        default: return s + d * (1 - s.a);
    }
}

// --------------------------------------------------------------------------------- what a Java object holds ---

struct Thing { virtual ~Thing() = default; };
struct MatThing final : Thing { Mat m; };
struct PathThing final : Thing { G::Path p; int fill = 0; };   // 0 winding, 1 even-odd, 2 and 3 the same turned inside out
struct PictureThing final : Thing { std::shared_ptr<Picture> p; };
struct ModeThing final : Thing { int mode = SrcOver; };
struct FlagsThing final : Thing { uint32_t clear = 0, set = 0; };   // PaintFlagsDrawFilter
struct BlurThing final : Thing {       // a MaskFilter: a blur, or another value for each
    float radius = 0;
    int style = 0;
    std::vector<uint8_t> table;
};
struct EffectThing final : Thing {
    std::vector<float> dash;
    float phase = 0;
    std::shared_ptr<EffectThing> outer, inner;   // one after the other, or both side by side
    bool sum = false;
};
struct FilterThing final : Thing {
    int kind = 0;             // 0: `mode` with `color`, 1: times `color` plus `add`, 2: `matrix`
    uint32_t color = 0, add = 0;
    int mode = 0;
    std::array<float, 20> matrix{};
    Px operator()(Px p) const {
        if (kind == 0) return blended(pxOf(color), p, mode);
        const float k = p.a > 0 ? 1 / p.a : 0;
        float r = p.r * k, g = p.g * k, b = p.b * k, a = p.a;
        if (kind == 1) {
            const auto one = [&](float v, int shift) { return std::min(1.f, v * float(color >> shift & 255) / 255 + float(add >> shift & 255) / 255); };
            r = one(r, 16), g = one(g, 8), b = one(b, 0);
        } else {
            const auto row = [&](size_t at) { return std::clamp(matrix[at] * r + matrix[at + 1] * g + matrix[at + 2] * b + matrix[at + 3] * a + matrix[at + 4] / 255, 0.f, 1.f); };
            const Px out{row(0), row(5), row(10), row(15)};
            r = out.r, g = out.g, b = out.b, a = out.a;
        }
        return {r * a, g * a, b * a, a};
    }
};

Px pixelAt(const G::Image& image, int x, int y) {
    const uint8_t* p = image.rgba.data() + (size_t(y) * size_t(image.width) + size_t(x)) * 4;
    constexpr float k = 1.f / 255;
    return {p[0] * k, p[1] * k, p[2] * k, p[3] * k};
}
int tiled(int at, int size, int mode) {   // 0 clamp, 1 repeat, 2 mirror
    if (mode == 0) return std::clamp(at, 0, size - 1);
    const int span = mode == 2 ? size * 2 : size;
    at = (at % span + span) % span;
    return at >= size ? span - 1 - at : at;
}
// Between the four pixels around a place.
template <typename At> Px smoothAt(float x, float y, At at) {
    x -= .5f, y -= .5f;
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    const float fx = x - float(ix), fy = y - float(iy);
    return mixed(mixed(at(ix, iy), at(ix + 1, iy), fx), mixed(at(ix, iy + 1), at(ix + 1, iy + 1), fx), fy);
}

struct ShaderThing final : Thing {
    enum Kind { Line, Round, Sweep, Tiles, Both } kind = Line;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0, radius = 1;
    std::vector<Px> colors;
    std::vector<float> places;
    int tileX = 0, tileY = 0, mode = SrcOver;
    std::shared_ptr<Picture> picture;
    std::shared_ptr<ShaderThing> a, b;
    Mat local;
    std::optional<Mat> back;   // from the screen to its own place, for what is being drawn

    void prepare(const Mat& to) {
        back = (to * local).inverse();
        if (a) a->prepare(to * local);
        if (b) b->prepare(to * local);
    }
    Px ramp(float t) const {
        if (colors.empty()) return {};
        if (tileX == 1) t -= std::floor(t);
        else if (tileX == 2) { t = std::fabs(std::fmod(t, 2.f)); if (t > 1) t = 2 - t; }
        t = std::clamp(t, 0.f, 1.f);
        const size_t n = colors.size();
        const auto place = [&](size_t i) { return places.size() == n ? places[i] : n > 1 ? float(i) / float(n - 1) : 0; };
        if (t <= place(0)) return colors.front();
        for (size_t i = 1; i < n; ++i)
            if (t <= place(i)) { const float gap = place(i) - place(i - 1); return gap > 0 ? mixed(colors[i - 1], colors[i], (t - place(i - 1)) / gap) : colors[i]; }
        return colors.back();
    }
    Px at(float sx, float sy, bool smooth) const {
        if (!back) return {};
        if (kind == Both) return a && b ? blended(b->at(sx, sy, smooth), a->at(sx, sy, smooth), mode) : Px{};
        const auto p = back->map(sx, sy);
        return inside(p.x, p.y, smooth);
    }
    Px inside(float x, float y, bool smooth) const {   // at a place of its own
        const G::Point p{x, y};
        switch (kind) {
            case Line: {
                const float dx = x1 - x0, dy = y1 - y0, length = dx * dx + dy * dy;
                return ramp(length > 0 ? ((p.x - x0) * dx + (p.y - y0) * dy) / length : 0);
            }
            case Round: return ramp(std::hypot(p.x - x0, p.y - y0) / radius);
            case Sweep: { const float turn = std::atan2(p.y - y0, p.x - x0) / (2 * kPi); return ramp(turn < 0 ? turn + 1 : turn); }
            case Tiles: {
                const auto& image = *picture->image;
                if (!image.width || !image.height) return {};
                const auto pixel = [&](int x, int y) { return pixelAt(image, tiled(x, image.width, tileX), tiled(y, image.height, tileY)); };
                return smooth ? smoothAt(p.x, p.y, pixel) : pixel(int(std::floor(p.x)), int(std::floor(p.y)));
            }
            case Both: return a && b ? blended(b->inside(x, y, smooth), a->inside(x, y, smooth), mode) : Px{};
        }
        return {};
    }
};

// A font. What it has no glyph for, the host's own font draws (Chinese, symbols).
struct FaceThing final : Thing {
    std::shared_ptr<G::TrueTypeFont> font;
    int style = 0;                    // 1 bold, 2 italic: as asked for
    bool thicken = false, lean = false;   // the font itself isn't
    std::mutex mutex;
    std::unordered_map<uint64_t, G::Path> outlines;   // (glyph, size) -> where the baseline starts at 0, y down
    G::Path outline(int glyph, float size) {
        const uint64_t key = uint64_t(uint32_t(glyph)) << 32 | std::bit_cast<uint32_t>(size);
        std::lock_guard lock(mutex);
        if (const auto known = outlines.find(key); known != outlines.end()) return known->second;
        G::Path p = font->outline(glyph, size);
        for (auto& sub : p.subpaths) for (auto& at : sub) at = {lean ? at.x + at.y * .25f : at.x, -at.y};
        if (thicken) {
            const auto edge = G::strokeToPath(p, size / 24, 0, 0, 4, {}, 0);
            p.subpaths.insert(p.subpaths.end(), edge.subpaths.begin(), edge.subpaths.end());
            p.closed.insert(p.closed.end(), edge.closed.begin(), edge.closed.end());
        }
        if (outlines.size() > 2048) outlines.clear();
        return outlines.emplace(key, std::move(p)).first->second;
    }
};

template <size_t N> std::vector<uint8_t> unpacked(const uint64_t (&words)[N], size_t size) {
    std::vector<uint8_t> bytes(size);
    std::memcpy(bytes.data(), words, size);
    return bytes;
}
std::shared_ptr<FaceThing> faceFrom(std::shared_ptr<G::TrueTypeFont> font, int style, int has) {
    auto face = std::make_shared<FaceThing>();
    face->font = std::move(font), face->style = style;
    face->thicken = style & ~has & 1, face->lean = style & ~has & 2;
    return face;
}
// Android 4's own font (boot/NOTICE.txt); families that it doesn't have come from the host.
std::shared_ptr<FaceThing> faceNamed(const std::string& family, int style) {
    style &= 3;
    if (family == "serif" || family == "monospace" || family == "Times New Roman" || family == "Courier New") {
        const bool serif = family == "serif" || family.starts_with("Times");
        if (auto font = G::TrueTypeFont::load(G::textBackend().fontFile({serif ? "Times New Roman" : "Courier New", 16, (style & 1) != 0, (style & 2) != 0}))) return faceFrom(font, style, int(font->traits() & 3));
    }
    static const auto regular = G::TrueTypeFont::load(unpacked(kRobotoRegular, kRobotoRegularSize)), bold = G::TrueTypeFont::load(unpacked(kRobotoBold, kRobotoBoldSize)),
                      italic = G::TrueTypeFont::load(unpacked(kRobotoItalic, kRobotoItalicSize));
    return style & 1 ? faceFrom(bold, style, 1) : style & 2 ? faceFrom(italic, style, 2) : faceFrom(regular, style, 0);
}

struct PaintThing final : Thing {
    enum Flag : uint32_t { AntiAlias = 1, Smooth = 2, Underline = 8, Strike = 16, FakeBold = 32, Linear = 64, Subpixel = 128 };
    uint32_t flags = 0, color = 0xFF000000, shadowColor = 0;
    int style = 0, cap = 0, join = 0, align = 0, hinting = 1, mode = SrcOver;
    float width = 0, miter = 4, textSize = 12, scaleX = 1, skewX = 0, shadowBlur = 0, shadowX = 0, shadowY = 0;
    std::shared_ptr<ShaderThing> shader;
    std::shared_ptr<FilterThing> filter;
    std::shared_ptr<EffectThing> effect;
    std::shared_ptr<BlurThing> blur;
    std::shared_ptr<FaceThing> face;
    FaceThing& font() const {
        static const auto plain = faceNamed("", 0);
        return face ? *face : *plain;
    }
};

struct PathMeasureThing final : Thing {
    struct Part { std::vector<G::Point> points; std::vector<float> at; bool closed; };   // `at`: how far along each point is
    std::vector<Part> parts;
    size_t now = 0;
    void set(const G::Path* path, bool close) {
        parts.clear(), now = 0;
        for (size_t i = 0; path && i < path->subpaths.size(); ++i) {
            Part part{path->subpaths[i], {0}, path->closed[i] || close};
            if (part.closed && !part.points.empty()) part.points.push_back(part.points.front());
            for (size_t k = 1; k < part.points.size(); ++k) part.at.push_back(part.at.back() + std::hypot(part.points[k].x - part.points[k - 1].x, part.points[k].y - part.points[k - 1].y));
            if (part.at.back() > 0) parts.push_back(std::move(part));
        }
    }
    float length() const { return now < parts.size() ? parts[now].at.back() : 0; }
    std::pair<G::Point, G::Point> place(float distance) const {   // where, and which way
        const auto& part = parts[now];
        distance = std::clamp(distance, 0.f, part.at.back());
        size_t k = 1;
        while (k + 1 < part.at.size() && part.at[k] < distance) ++k;
        const float step = part.at[k] - part.at[k - 1], t = step > 0 ? (distance - part.at[k - 1]) / step : 0;
        const G::Point p = part.points[k - 1], q = part.points[k];
        const float n = std::max(std::hypot(q.x - p.x, q.y - p.y), 1e-9f);
        return {{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t}, {(q.x - p.x) / n, (q.y - p.y) / n}};
    }
};

// An area made of rectangles that don't touch each other's inside.
struct RegionWalk final : Thing { std::vector<std::array<int32_t, 4>> rects; size_t at = 0; };
struct RegionThing final : Thing {
    struct R { int32_t l, t, r, b; bool operator==(const R&) const = default; };
    std::vector<R> rects;
    R bounds() const {
        if (rects.empty()) return {0, 0, 0, 0};
        R all = rects.front();
        for (const auto& r : rects) all = {std::min(all.l, r.l), std::min(all.t, r.t), std::max(all.r, r.r), std::max(all.b, r.b)};
        return all;
    }
    bool has(int32_t x, int32_t y) const { return std::any_of(rects.begin(), rects.end(), [&](const R& r) { return x >= r.l && x < r.r && y >= r.t && y < r.b; }); }
    // 0 difference, 1 intersect, 2 union, 3 xor, 4 difference the other way round, 5 just `b`.
    static std::vector<R> combined(const std::vector<R>& a, const std::vector<R>& b, int op) {
        std::vector<int32_t> ys;
        for (const auto* side : {&a, &b}) for (const auto& r : *side) ys.push_back(r.t), ys.push_back(r.b);
        std::sort(ys.begin(), ys.end()), ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
        std::vector<R> out;
        for (size_t i = 0; i + 1 < ys.size(); ++i) {
            const int32_t top = ys[i], bottom = ys[i + 1];
            std::vector<std::pair<int32_t, int>> edges;   // where something begins or ends: +1, -1 for a and +1000, -1000 for b
            for (const auto& [side, weight] : {std::pair{&a, 1}, {&b, 1000}})
                for (const auto& r : *side) if (r.t <= top && r.b >= bottom) edges.emplace_back(r.l, weight), edges.emplace_back(r.r, -weight);
            std::sort(edges.begin(), edges.end());
            int in = 0;
            const size_t row = out.size();
            for (size_t k = 0; k + 1 < edges.size(); ++k) {
                in += edges[k].second;
                const bool inA = in % 1000, inB = in >= 1000;
                const bool keep = op == 0 ? inA && !inB : op == 1 ? inA && inB : op == 2 ? inA || inB : op == 3 ? inA != inB : op == 4 ? inB && !inA : inB;
                if (!keep || edges[k].first == edges[k + 1].first) continue;
                if (out.size() > row && out.back().r == edges[k].first) out.back().r = edges[k + 1].first;
                else out.push_back({edges[k].first, top, edges[k + 1].first, bottom});
            }
        }
        // A row just like the one above it makes that one taller.
        std::vector<R> tidy;
        for (const auto& r : out) {
            const auto above = std::find_if(tidy.begin(), tidy.end(), [&](const R& up) { return up.l == r.l && up.r == r.r && up.b == r.t; });
            if (above != tidy.end()) above->b = r.b;
            else tidy.push_back(r);
        }
        return tidy;
    }
};

// android.graphics.Camera: where a flat picture comes to lie that is turned in space.
struct CameraThing final : Thing {
    using Space = std::array<float, 12>;   // three rows of four; y up
    Space now{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::vector<Space> saved;
    float x = 0, y = 0, z = -576;   // the eye: 8 inches away
    void add(const Space& by) {
        Space out;
        for (size_t r = 0; r < 3; ++r)
            for (size_t c = 0; c < 4; ++c) out[r * 4 + c] = now[r * 4] * by[c] + now[r * 4 + 1] * by[4 + c] + now[r * 4 + 2] * by[8 + c] + (c == 3 ? now[r * 4 + 3] : 0);
        now = out;
    }
    void turn(int axis, float degrees) {
        const float a = degrees * kPi / 180, s = std::sin(a), c = std::cos(a);
        add(axis == 0 ? Space{1, 0, 0, 0, 0, c, -s, 0, 0, s, c, 0} : axis == 1 ? Space{c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0} : Space{c, -s, 0, 0, s, c, 0, 0, 0, 0, 1, 0});
    }
    Mat matrix() const {   // (x, y) of the picture is (x, -y, 0) in space
        const float far = -z;
        const auto row = [&](size_t r) { return std::array{now[r * 4], -now[r * 4 + 1], now[r * 4 + 3]}; };
        const auto px = row(0), py = row(1), pz = row(2);
        Mat m;
        for (size_t i = 0; i < 3; ++i) {
            const float w = pz[i] / far + (i == 2 ? 1 : 0), one = i == 2 ? 1 : 0;
            m.v[i] = px[i] - x * one + x * w, m.v[3 + i] = -(py[i] - y * one) - y * w, m.v[6 + i] = w;
        }
        for (auto& v : m.v) v /= pz[2] / far + 1;
        return m;
    }
};

// ------------------------------------------------------------------------------------------------- canvases ---

struct Board final : Thing {
    std::shared_ptr<Picture> target;
    Mat m;
    G::Clip clip;
    struct Saved {
        Mat m;
        G::Clip clip;
        std::shared_ptr<Picture> below;   // what the layer that began here goes onto
        PaintThing how;
        std::optional<G::Clip> open;      // only this part is a layer: what is drawn past it is on `below` all the same
    };
    std::vector<Saved> saved;
    std::shared_ptr<FlagsThing> flags;

    void onto(std::shared_ptr<Picture> picture) {
        target = std::move(picture);   // what was moved and turned before, stays (Bitmap.createBitmap with a matrix)
        const G::Clip all{0, 0, target ? target->image->width : 0, target ? target->image->height : 0, nullptr};
        // What was saved on the other bitmap comes back on this one, and only as much of it as there is (Skia's setDevice).
        const auto within = [&](const G::Clip& c) { return all.x1 && c.x0 < c.x1 && c.y0 < c.y1 ? G::intersectClip(c, path({0, 0, float(all.x1), float(all.y1)}), false) : G::Clip{}; };
        size_t first = saved.size();
        while (first && !saved[first - 1].below) --first;   // those before a layer go back onto what is below it
        for (size_t i = first; i < saved.size(); ++i) saved[i].clip = i ? within(saved[i].clip) : all;
        clip = saved.empty() ? all : within(clip);
    }
    bool empty() const { return !target || clip.x0 >= clip.x1 || clip.y0 >= clip.y1; }
    int save() { saved.push_back({m, clip, nullptr, {}, {}}); return int(saved.size()); }
    enum { ClipToLayer = 16 };
    int saveLayer(const Box* bounds, const PaintThing& how, int flags) {
        saved.push_back({m, clip, target, how, {}});
        if (bounds && (flags & ClipToLayer)) clipTo(path(*bounds), false, 1);
        if (target) {
            auto layer = std::make_shared<Picture>();
            layer->image = std::make_shared<G::Image>();
            layer->image->width = target->image->width, layer->image->height = target->image->height;
            layer->image->rgba.resize(target->image->rgba.size());
            if (bounds && !(flags & ClipToLayer)) {
                // The layer is as large as the canvas, so its rest can hold what is below. It goes back at the end.
                const Box on = mapped(m, *bounds);
                G::Clip part = clip;
                const auto at = [](float v, int low, int high) { return int(std::clamp(v, float(low), float(high))); };
                part.x0 = at(std::floor(on.l), clip.x0, clip.x1), part.x1 = at(std::ceil(on.r), part.x0, clip.x1);
                part.y0 = at(std::floor(on.t), clip.y0, clip.y1), part.y1 = at(std::ceil(on.b), part.y0, clip.y1);
                part.mask = nullptr;
                copyAround(part, *target->image, *layer->image);
                layer->alpha = true;
                saved.back().open = part;
            }
            target = std::move(layer);
        }
        return int(saved.size());
    }
    void restore() {
        if (saved.empty()) raise(u"Ljava/lang/IllegalStateException;", u"Underflow in restore");
        Saved back = std::move(saved.back());
        saved.pop_back();
        if (back.below) {
            const auto layer = std::move(target);
            target = back.below;
            m = {};
            clip = back.clip;
            if (back.open) {
                copyAround(*back.open, *layer->image, *target->image);
                ++target->generation;
                G::Path part;
                part.addRect({float(back.open->x0), float(back.open->y0), float(back.open->x1 - back.open->x0), float(back.open->y1 - back.open->y0)});
                clipDevice(part, false, 1);
            }
            drawPicture(*layer, {0, 0, float(layer->image->width), float(layer->image->height)}, {}, back.how);   // what was clipped then, is
        }
        m = back.m, clip = back.clip;
    }
    // What is in the clip but not in `part`.
    void copyAround(const G::Clip& part, const G::Image& from, G::Image& to) const {
        for (int y = clip.y0; y < clip.y1; ++y) {
            const auto row = [&](int x0, int x1) {
                const size_t at = (size_t(y) * size_t(from.width) + size_t(x0)) * 4;
                if (x1 > x0) std::memcpy(to.rgba.data() + at, from.rgba.data() + at, size_t(x1 - x0) * 4);
            };
            if (y < part.y0 || y >= part.y1) row(clip.x0, clip.x1);
            else row(clip.x0, part.x0), row(part.x1, clip.x1);
        }
    }
    static G::Path path(const Box& b) { G::Path p; p.addRect(rectOf(b)); return p; }

    bool clipTo(const G::Path& own, bool evenOdd, int op, bool inverse = false) { return clipDevice(m.map(own), evenOdd, op, inverse); }
    bool clipDevice(const G::Path& device, bool evenOdd, int op, bool inverse = false) {
        if (!target) return false;
        const int w = target->image->width, h = target->image->height;
        const G::Clip all{0, 0, w, h, nullptr};
        if (op == 1 && !inverse) clip = device.empty() ? G::Clip{} : G::intersectClip(clip, device, evenOdd);
        else {
            const G::Clip other = device.empty() ? G::Clip{} : G::intersectClip(all, device, evenOdd);
            auto mask = std::make_shared<std::vector<uint8_t>>(size_t(w) * size_t(h));
            int x0 = w, y0 = h, x1 = 0, y1 = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const int a = clip.at(x, y), b = inverse ? 255 - other.at(x, y) : other.at(x, y);
                    const int both = a * b / 255;
                    const int v = op == 0 ? a - both : op == 1 ? both : op == 2 ? a + b - both : op == 3 ? a + b - 2 * both : op == 4 ? b - both : b;
                    if (v <= 0) continue;
                    (*mask)[size_t(y) * size_t(w) + size_t(x)] = uint8_t(std::min(v, 255));
                    x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
                }
            clip = {};
            if (x1 > x0) {
                clip = {x0, y0, x1, y1, std::make_shared<std::vector<uint8_t>>(size_t(x1 - x0) * size_t(y1 - y0))};
                bool whole = true;
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) {
                        const uint8_t v = (*mask)[size_t(y) * size_t(w) + size_t(x)];
                        whole = whole && v == 255;
                        (*clip.mask)[size_t(y - y0) * size_t(x1 - x0) + size_t(x - x0)] = v;
                    }
                if (whole) clip.mask = nullptr;
            }
        }
        return !empty();
    }
    std::optional<Box> clipBounds() const {
        if (empty()) return std::nullopt;
        const auto back = m.inverse();
        if (!back) return std::nullopt;
        return mapped(*back, {float(clip.x0), float(clip.y0), float(clip.x1), float(clip.y1)});
    }
    static Box mapped(const Mat& by, const Box& b) {
        Box out{INFINITY, INFINITY, -INFINITY, -INFINITY};
        for (const auto& p : {by.map(b.l, b.t), by.map(b.r, b.t), by.map(b.r, b.b), by.map(b.l, b.b)})
            out = {std::min(out.l, p.x), std::min(out.t, p.y), std::max(out.r, p.x), std::max(out.b, p.y)};
        return out;
    }

    // The source goes onto the pixels in [x0,x1) x [y0,y1) that are in the clip, as much as `cover` says (none: wholly).
    template <typename Source> void put(int x0, int y0, int x1, int y1, const uint8_t* cover, int mode, Source source) {
        x0 = std::max(x0, clip.x0), y0 = std::max(y0, clip.y0), x1 = std::min(x1, clip.x1), y1 = std::min(y1, clip.y1);
        auto& image = *target->image;
        for (int y = y0; y < y1; ++y) {
            uint8_t* out = image.rgba.data() + (size_t(y) * size_t(image.width) + size_t(x0)) * 4;
            for (int x = x0; x < x1; ++x, out += 4) {
                int k = clip.mask ? clip.at(x, y) : 255;
                if (cover) k = k * cover[size_t(y) * size_t(image.width) + size_t(x)] / 255;
                if (!k) continue;
                const Px s = source(x, y);
                if (mode == SrcOver && s.a <= 0) continue;
                constexpr float unit = 1.f / 255;
                const Px d{out[0] * unit, out[1] * unit, out[2] * unit, out[3] * unit};
                Px to = blended(s, d, mode);
                if (k != 255) to = mixed(d, to, float(k) * unit);
                out[0] = byteOf(to.r), out[1] = byteOf(to.g), out[2] = byteOf(to.b), out[3] = target->alpha ? byteOf(to.a) : uint8_t(255);
            }
        }
        ++target->generation;
    }

    uint32_t flagsOf(const PaintThing& p) const { return flags ? (p.flags & ~flags->clear) | flags->set : p.flags; }

    // A shape on the screen, filled with what the paint says.
    void fill(const G::Path& device, bool evenOdd, const PaintThing& paint, bool inverse = false) {
        if (empty()) return;
        if (paint.shadowColor >> 24 && paint.shadowBlur > 0) {
            PaintThing shadow = paint;
            const uint32_t alpha = paint.shadowColor >> 24 == 255 ? paint.color >> 24 : paint.shadowColor >> 24;
            shadow.color = (paint.shadowColor & 0xFFFFFF) | alpha << 24;
            shadow.shader = nullptr, shadow.filter = nullptr, shadow.shadowColor = 0;
            shadow.blur = std::make_shared<BlurThing>();
            shadow.blur->radius = paint.shadowBlur;
            fill(Mat::translate(paint.shadowX, paint.shadowY).map(device), evenOdd, shadow, inverse);
        }
        const bool soft = flagsOf(paint) & PaintThing::AntiAlias;
        if (!paint.shader && !paint.filter && !paint.blur && !inverse && soft && target->alpha && (paint.mode == SrcOver || paint.mode == Src || paint.mode == Clear)) {
            auto surface = target->image->surface();
            const uint32_t c = paint.color;
            G::fillPath(surface, device, evenOdd, {float(c >> 16 & 255) / 255, float(c >> 8 & 255) / 255, float(c & 255) / 255, float(c >> 24) / 255}, clip,
                        paint.mode == SrcOver ? G::BlendMode::Normal : paint.mode == Src ? G::BlendMode::Copy : G::BlendMode::Clear);
            ++target->generation;
            return;
        }
        const float grow = paint.blur ? std::ceil(paint.blur->radius * m.size()) * 2 : 0;
        const auto b = boxOf(device.bounds());
        int x0 = clip.x0, y0 = clip.y0, x1 = clip.x1, y1 = clip.y1;
        if (!inverse) {
            if (device.empty()) return;
            x0 = std::max(x0, int(std::floor(std::max(b.l - grow, -1e6f)))), y0 = std::max(y0, int(std::floor(std::max(b.t - grow, -1e6f))));
            x1 = std::min(x1, int(std::ceil(std::min(b.r + grow, 1e6f))) + 1), y1 = std::min(y1, int(std::ceil(std::min(b.b + grow, 1e6f))) + 1);
        }
        if (x0 >= x1 || y0 >= y1) return;
        const int w = target->image->width, wide = x1 - x0;
        std::vector<uint8_t> part, cover(size_t(w) * size_t(target->image->height));
        if (!device.empty()) G::rasterize(device, evenOdd, x0, y0, x1, y1, part);
        part.resize(size_t(wide) * size_t(y1 - y0));
        for (auto& v : part) {
            if (!soft && !paint.blur) v = v >= 128 ? 255 : 0;
            if (inverse) v = uint8_t(255 - v);
        }
        if (paint.blur) soften(part, wide, y1 - y0, m.size(), *paint.blur);
        for (int y = y0; y < y1; ++y) std::memcpy(cover.data() + size_t(y) * size_t(w) + size_t(x0), part.data() + size_t(y - y0) * size_t(wide), size_t(wide));
        paintOver(x0, y0, x1, y1, cover.data(), paint);
    }
    void paintOver(int x0, int y0, int x1, int y1, const uint8_t* cover, const PaintThing& paint) {
        if (paint.shader) {
            paint.shader->prepare(m);
            const float alpha = float(paint.color >> 24) / 255;
            const bool smooth = flagsOf(paint) & PaintThing::Smooth;
            put(x0, y0, x1, y1, cover, paint.mode, [&](int x, int y) {
                const Px p = paint.shader->at(float(x) + .5f, float(y) + .5f, smooth) * alpha;
                return paint.filter ? (*paint.filter)(p) : p;
            });
        } else {
            const Px p = paint.filter ? (*paint.filter)(pxOf(paint.color)) : pxOf(paint.color);
            put(x0, y0, x1, y1, cover, paint.mode, [&](int, int) { return p; });
        }
    }
    // Three times the average of what is around: close to what Skia's blur gives. Styles: 0 normal, 1 solid, 2 outer, 3 inner.
    static void soften(std::vector<uint8_t>& mask, int w, int h, float size, const BlurThing& how) {
        if (!how.table.empty()) {
            for (auto& v : mask) v = how.table[v];
            return;
        }
        const float radius = how.radius * size;
        const int style = how.style;
        const int reach = std::max(1, int(radius * .6f + .5f));
        const std::vector<uint8_t> sharp = mask;
        std::vector<uint8_t> next(mask.size());
        const auto pass = [&](int lines, int length, size_t step, size_t stride) {
            for (int line = 0; line < lines; ++line) {
                const uint8_t* from = mask.data() + size_t(line) * stride;
                uint8_t* to = next.data() + size_t(line) * stride;
                int sum = 0;
                for (int i = 0; i < std::min(reach, length); ++i) sum += from[size_t(i) * step];
                for (int i = 0; i < length; ++i) {
                    if (i + reach < length) sum += from[size_t(i + reach) * step];
                    if (i - reach - 1 >= 0) sum -= from[size_t(i - reach - 1) * step];
                    to[size_t(i) * step] = uint8_t(sum / (2 * reach + 1));
                }
            }
            mask.swap(next);
        };
        for (int times = 0; times < 3; ++times) pass(h, w, 1, size_t(w)), pass(w, h, size_t(w), 1);
        for (size_t i = 0; style && i < mask.size(); ++i)
            mask[i] = style == 1 ? std::max(mask[i], sharp[i]) : style == 2 ? uint8_t(mask[i] * (255 - sharp[i]) / 255) : uint8_t(mask[i] * sharp[i] / 255);
    }

    // A shape in the canvas's own measure: filled, its edge drawn, or both.
    void draw(const PathThing& shape, const PaintThing& paint) {
        const bool inverse = shape.fill & 2;
        if (paint.style != 1 && !paint.effect) fill(m.map(shape.p), shape.fill & 1, paint, inverse);
        else if (paint.style != 1) fill(m.map(filled(shape.p, *paint.effect)), shape.fill & 1, paint, inverse);
        if (paint.style == 0) return;
        fill(edge(shape.p, paint), false, paint);
    }
    static G::Path filled(const G::Path& p, const EffectThing& e) {
        if (e.outer && e.inner) {
            if (!e.sum) return filled(filled(p, *e.inner), *e.outer);
            G::Path all = filled(p, *e.outer), more = filled(p, *e.inner);
            all.subpaths.insert(all.subpaths.end(), more.subpaths.begin(), more.subpaths.end()), all.closed.insert(all.closed.end(), more.closed.begin(), more.closed.end());
            return all;
        }
        if (e.dash.empty()) return p;
        // The dashes as paths of their own.
        PathMeasureThing measure;
        measure.set(&p, false);
        G::Path out;
        float round = 0;
        for (const float d : e.dash) round += d;
        if (round <= 0) return p;
        for (; measure.now < measure.parts.size(); ++measure.now) {
            float at = -std::fmod(std::max(e.phase, 0.f), round);
            size_t i = 0;
            for (const float length = measure.length(); at < length && out.subpaths.size() < 100000; at += e.dash[i], i = (i + 1) % e.dash.size())
                if (i % 2 == 0 && at + e.dash[i] > 0) segment(measure, std::max(at, 0.f), std::min(at + e.dash[i], length), out, true);
        }
        return out;
    }
    static void segment(const PathMeasureThing& of, float from, float to, G::Path& out, bool move) {
        const auto& part = of.parts[of.now];
        const auto first = of.place(from).first;
        if (move || !out.hasCurrent) out.moveTo(first); else out.lineTo(first);
        for (size_t k = 1; k < part.at.size(); ++k) if (part.at[k] > from && part.at[k] < to) out.lineTo(part.points[k]);
        out.lineTo(of.place(to).first);
    }
    G::Path edge(const G::Path& own, const PaintThing& paint) const {
        const G::Path p = paint.effect ? filled(own, *paint.effect) : own;
        if (paint.width <= 0) return G::strokeToPath(m.map(p), 1, paint.cap, paint.join, paint.miter, {}, 0);   // a hairline is one pixel
        return m.map(G::strokeToPath(p, paint.width, paint.cap, paint.join, paint.miter, {}, 0));
    }

    // Triangles whose corners have a place in the shader's picture or a colour.
    struct Corner { G::Point at, in; Px color; };
    void triangle(const Corner& a, const Corner& b, const Corner& c, const PaintThing& paint, bool pictured, bool colored) {
        const G::Point p = m.map(a.at), q = m.map(b.at), r = m.map(c.at);
        const float area = (q.x - p.x) * (r.y - p.y) - (r.x - p.x) * (q.y - p.y);
        if (empty() || std::fabs(area) < 1e-6f) return;
        const auto low = [](float u, float v, float w) { return int(std::floor(std::clamp(std::min({u, v, w}), -1e6f, 1e6f))); };
        const auto high = [](float u, float v, float w) { return int(std::ceil(std::clamp(std::max({u, v, w}), -1e6f, 1e6f))); };
        const int x0 = std::max(low(p.x, q.x, r.x), clip.x0), y0 = std::max(low(p.y, q.y, r.y), clip.y0), x1 = std::min(high(p.x, q.x, r.x), clip.x1), y1 = std::min(high(p.y, q.y, r.y), clip.y1);
        if (x0 >= x1 || y0 >= y1) return;
        const bool smooth = flagsOf(paint) & PaintThing::Smooth;
        const float alpha = float(paint.color >> 24) / 255;
        // A pixel on the edge of two triangles belongs to one of them.
        const auto owns = [](G::Point from, G::Point to, float side) { return side > 0 || (side == 0 && (to.y < from.y || (to.y == from.y && to.x > from.x))); };
        const float way = area > 0 ? 1.f : -1.f;
        put(x0, y0, x1, y1, nullptr, paint.mode == Src ? int(SrcOver) : paint.mode, [&](int x, int y) -> Px {
            const float sx = float(x) + .5f, sy = float(y) + .5f;
            const float u = ((q.x - sx) * (r.y - sy) - (r.x - sx) * (q.y - sy)) * way, v = ((r.x - sx) * (p.y - sy) - (p.x - sx) * (r.y - sy)) * way, w = ((p.x - sx) * (q.y - sy) - (q.x - sx) * (p.y - sy)) * way;
            const bool in = way > 0 ? owns(q, r, u) && owns(r, p, v) && owns(p, q, w) : owns(r, q, u) && owns(p, r, v) && owns(q, p, w);
            if (!in) return {};
            const float all = u + v + w, i = u / all, j = v / all, k = w / all;
            Px s = pxOf(paint.color);
            if (colored) s = a.color * i + b.color * j + c.color * k;
            if (pictured && paint.shader) {
                const Px t = paint.shader->inside(a.in.x * i + b.in.x * j + c.in.x * k, a.in.y * i + b.in.y * j + c.in.y * k, smooth) * alpha;
                s = colored ? Px{s.r * t.r, s.g * t.g, s.b * t.b, s.a * t.a} : t;
            }
            return paint.filter ? (*paint.filter)(s) : s;
        });
    }

    // How much a picture covers, with a mask filter on it and as much room around it as that needs.
    static std::shared_ptr<Picture> shapeOf(const Picture& from, const BlurThing* how, int& room) {
        const int w = from.image->width, h = from.image->height;
        room = how ? int(std::ceil(how->radius)) * 2 : 0;
        const int wide = w + 2 * room, high = h + 2 * room;
        std::vector<uint8_t> mask(size_t(wide) * size_t(high));
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) mask[size_t(y + room) * size_t(wide) + size_t(x + room)] = from.image->rgba[(size_t(y) * size_t(w) + size_t(x)) * 4 + 3];
        if (how) soften(mask, wide, high, 1, *how);
        auto made = std::make_shared<Picture>();
        made->config = 2;
        made->image = std::make_shared<G::Image>();
        made->image->width = wide, made->image->height = high;
        made->image->rgba.resize(mask.size() * 4);
        for (size_t i = 0; i < mask.size(); ++i) made->image->rgba[i * 4 + 3] = mask[i];
        return made;
    }

    // Part of a picture, brought from its own place by `to` and the canvas's matrix.
    void drawPicture(const Picture& picture, const Box& part, const Mat& to, const PaintThing& paint) {
        if (empty() || !picture.image) return;
        if (paint.blur && picture.config == 2) {
            PaintThing plainly = paint;
            plainly.blur = nullptr;
            int room = 0;
            const auto shape = shapeOf(picture, paint.blur.get(), room);
            const auto k = float(room);
            return drawPicture(*shape, {part.l, part.t, part.r + 2 * k, part.b + 2 * k}, to * Mat::translate(-k, -k), plainly);
        }
        const G::Image& image = *picture.image;
        const Mat all = m * to;
        const Box on = mapped(all, part);
        if (!(on.r > float(clip.x0) && on.l < float(clip.x1) && on.b > float(clip.y0) && on.t < float(clip.y1))) return;
        const int px0 = std::max(0, int(std::floor(part.l))), py0 = std::max(0, int(std::floor(part.t)));
        const int px1 = std::min(image.width, int(std::ceil(part.r))), py1 = std::min(image.height, int(std::ceil(part.b)));
        if (px0 >= px1 || py0 >= py1) return;
        const float alpha = float(paint.color >> 24) / 255;
        const bool mask = picture.config == 2, plain = !paint.filter && !mask && paint.mode == SrcOver;
        const int x0 = std::max(clip.x0, int(std::floor(on.l + .5f))), y0 = std::max(clip.y0, int(std::floor(on.t + .5f)));
        const int x1 = std::min(clip.x1, int(std::ceil(on.r - .5f))), y1 = std::min(clip.y1, int(std::ceil(on.b - .5f)));
        // Most pictures: as large as they are, on whole pixels.
        const float dx = all.v[2], dy = all.v[5];
        if (plain && all.upright() && all.v[0] == 1 && all.v[4] == 1 && !clip.mask && std::fabs(dx - std::round(dx)) < 1e-3f && std::fabs(dy - std::round(dy)) < 1e-3f) {
            const int ox = int(std::round(dx)), oy = int(std::round(dy)), k = int(paint.color >> 24);
            const int left = std::max(x0, px0 + ox), right = std::min(x1, px1 + ox), top = std::max(y0, py0 + oy), bottom = std::min(y1, py1 + oy);
            for (int y = top; y < bottom && left < right; ++y) {
                const uint8_t* from = image.rgba.data() + (size_t(y - oy) * size_t(image.width) + size_t(left - ox)) * 4;
                uint8_t* out = target->image->rgba.data() + (size_t(y) * size_t(target->image->width) + size_t(left)) * 4;
                over(out, from, size_t(right - left), k);
            }
            ++target->generation;
            return;
        }
        const auto back = all.inverse();
        if (!back) return;
        const bool smooth = flagsOf(paint) & PaintThing::Smooth;
        const Px tint = pxOf(paint.color);
        if (mask && paint.shader) paint.shader->prepare(m);
        const auto pixel = [&](int x, int y) { return pixelAt(image, std::clamp(x, px0, px1 - 1), std::clamp(y, py0, py1 - 1)); };
        const auto source = [&](int x, int y) -> Px {
            const auto p = back->map(float(x) + .5f, float(y) + .5f);
            Px s;
            if (p.x < part.l || p.y < part.t || p.x >= part.r || p.y >= part.b) return {};
            s = smooth ? smoothAt(p.x, p.y, pixel) : pixel(int(std::floor(p.x)), int(std::floor(p.y)));
            if (mask) s = (paint.shader ? paint.shader->at(float(x) + .5f, float(y) + .5f, smooth) * tint.a : tint) * s.a;
            else s = s * alpha;
            return paint.filter ? (*paint.filter)(s) : s;
        };
        if (paint.mode == SrcOver || (all.upright() && !(flagsOf(paint) & PaintThing::AntiAlias))) return put(x0, y0, x1, y1, nullptr, paint.mode, source);
        // Modes that also change what lies under an empty pixel: only where the picture is.
        std::vector<uint8_t> cover(target->image->rgba.size() / 4), some;
        G::rasterize(all.map(path(part)), false, x0, y0, x1, y1, some);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) cover[size_t(y) * size_t(target->image->width) + size_t(x)] = some[size_t(y - y0) * size_t(x1 - x0) + size_t(x - x0)];
        put(x0, y0, x1, y1, cover.data(), paint.mode, source);
    }
    static void over(uint8_t* out, const uint8_t* from, size_t count, int alpha) {
        for (size_t i = 0; i < count; ++i, out += 4, from += 4) {
            const int a = alpha == 255 ? from[3] : (from[3] * alpha + 127) / 255;
            if (a == 255) { std::memcpy(out, from, 4); continue; }
            if (!a) continue;
            for (int c = 0; c < 4; ++c) {
                const int s = alpha == 255 ? from[c] : (from[c] * alpha + 127) / 255, rest = out[c] * (255 - a) + 127;
                out[c] = uint8_t(std::min(255, s + rest / 255));
            }
        }
    }
};

// ----------------------------------------------------------------------------------------------------- text ---

std::vector<std::pair<char32_t, uint8_t>> letters(std::u16string_view text) {   // with how many chars each takes
    std::vector<std::pair<char32_t, uint8_t>> out;
    for (size_t i = 0; i < text.size(); ++i) {
        const char16_t c = text[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] < 0xE000) out.emplace_back(0x10000 + ((char32_t(c) - 0xD800) << 10) + (text[++i] - 0xDC00), uint8_t(2));
        else out.emplace_back(c, uint8_t(1));
    }
    return out;
}
std::string utf8(char32_t c) {
    std::string s;
    if (c < 0x80) s += char(c);
    else if (c < 0x800) s += char(0xC0 | c >> 6), s += char(0x80 | (c & 63));
    else if (c < 0x10000) s += char(0xE0 | c >> 12), s += char(0x80 | (c >> 6 & 63)), s += char(0x80 | (c & 63));
    else s += char(0xF0 | c >> 18), s += char(0x80 | (c >> 12 & 63)), s += char(0x80 | (c >> 6 & 63)), s += char(0x80 | (c & 63));
    return s;
}
bool unseen(char32_t c) { return c < 32 || (c >= 0x7F && c < 0xA0) || c == 0x200B || c == 0x200C || c == 0x200D || c == 0xFEFF || c == 0xFE0F; }
float widthOf(const PaintThing& paint, char32_t c) {
    if (unseen(c)) return 0;
    auto& face = paint.font();
    const int glyph = face.font->glyph(c);
    float w = glyph ? face.font->advance(glyph, paint.textSize) : G::textBackend().measure(utf8(c), {"Helvetica", paint.textSize}).width;
    if (face.thicken) w += paint.textSize / 48;
    w *= paint.scaleX;
    return paint.flags & (PaintThing::Linear | PaintThing::Subpixel) || paint.textSize < 4 ? w : std::round(w);   // letters stand on whole pixels
}
float widthOf(const PaintThing& paint, std::u16string_view text) {
    float all = 0;
    for (const auto& [c, n] : letters(text)) all += widthOf(paint, c);
    return all;
}
G::Path letterPath(const PaintThing& paint, int glyph) {
    G::Path p = paint.font().outline(glyph, paint.textSize);
    if (paint.scaleX != 1 || paint.skewX)
        for (auto& sub : p.subpaths) for (auto& at : sub) at = {at.x * paint.scaleX + at.y * paint.skewX, at.y};
    if (paint.flags & PaintThing::FakeBold) {
        const auto edge = G::strokeToPath(p, paint.textSize / 24, 0, 0, 4, {}, 0);
        p.subpaths.insert(p.subpaths.end(), edge.subpaths.begin(), edge.subpaths.end()), p.closed.insert(p.closed.end(), edge.closed.begin(), edge.closed.end());
    }
    return p;
}
void addMoved(G::Path& all, const G::Path& p, const Mat& by) {
    for (size_t i = 0; i < p.subpaths.size(); ++i) {
        auto& sub = all.subpaths.emplace_back(p.subpaths[i]);
        for (auto& at : sub) at = by.map(at);
        all.closed.push_back(p.closed[i]);
    }
}
// `place(x, letter's width)`: where a letter goes whose left end is x along the line. The host's own letters come to `picture`.
template <typename Place, typename Shown> G::Path textPath(const PaintThing& paint, std::u16string_view text, float x, Place place, Shown picture) {
    G::Path all;
    size_t at = 0;
    for (const auto& [c, n] : letters(text)) {
        const float w = widthOf(paint, c);
        if (!unseen(c)) {
            if (const int glyph = paint.font().font->glyph(c)) addMoved(all, letterPath(paint, glyph), place(x, w, at));
            else picture(c, place(x, w, at));
        }
        x += w, at += n;
    }
    return all;
}
void drawLetters(Board& board, const PaintThing& paint, const G::Path& shape) {
    PaintThing how = paint;
    PathThing letters;
    letters.p = shape;
    board.draw(letters, how);
}
auto hostLetter(Board& board, const PaintThing& paint) {
    return [&board, &paint](char32_t c, const Mat& at) {
        G::TextLayout layout;
        const float sharp = std::max(.5f, board.m.size());
        Picture letter;
        letter.image = G::textBackend().render(utf8(c), {"Helvetica", paint.textSize}, sharp, &layout);
        letter.config = 2;
        if (!letter.image || !letter.image->width) return;
        PaintThing how = paint;
        how.flags |= PaintThing::Smooth;
        board.drawPicture(letter, {0, 0, float(letter.image->width), float(letter.image->height)}, at * Mat::translate(0, -layout.ascent) * Mat::scale(1 / sharp, 1 / sharp), how);
    };
}
void drawText(Board& board, const PaintThing& paint, std::u16string_view text, float x, float y) {
    if (board.empty() || text.empty()) return;
    const float width = paint.align || paint.flags & (PaintThing::Underline | PaintThing::Strike) ? widthOf(paint, text) : 0;
    x -= paint.align == 1 ? width / 2 : paint.align == 2 ? width : 0;
    drawLetters(board, paint, textPath(paint, text, x, [&](float at, float, size_t) { return Mat::translate(at, y); }, hostLetter(board, paint)));
    for (const auto& [flag, up] : {std::pair{PaintThing::Underline, -1.f / 9}, {PaintThing::Strike, 6.f / 21}}) {
        if (!(paint.flags & flag)) continue;
        const float top = y - up * paint.textSize, thick = paint.textSize / 18;
        PathThing line;
        line.p = Board::path({x, top, x + width, top + thick});
        PaintThing how = paint;
        how.style = 0;
        board.draw(line, how);
    }
}
struct Metrics { float top, ascent, descent, bottom, leading; };
Metrics metricsOf(const PaintThing& paint) {
    const auto& font = *paint.font().font;
    const auto box = font.fontBBox();
    const float k = paint.textSize / float(std::max(font.unitsPerEm(), 1));
    const float ascent = -font.ascent(paint.textSize), descent = font.descent(paint.textSize);
    return {std::min(ascent, -(box.y + box.h) * k), ascent, descent, std::max(descent, -box.y * k), font.leading(paint.textSize)};
}
Box textBounds(const PaintThing& paint, std::u16string_view text) {
    Box all{INFINITY, INFINITY, -INFINITY, -INFINITY};
    const auto p = textPath(paint, text, 0, [](float x, float, size_t) { return Mat::translate(x, 0); }, [&](char32_t c, const Mat& at) {
        const auto size = G::textBackend().measure(utf8(c), {"Helvetica", paint.textSize});
        all = {std::min(all.l, at.v[2]), std::min(all.t, -size.ascent), std::max(all.r, at.v[2] + size.width), std::max(all.b, size.descent)};
    });
    if (!p.empty()) {
        const auto b = boxOf(p.bounds());
        all = {std::min(all.l, b.l), std::min(all.t, b.t), std::max(all.r, b.r), std::max(all.b, b.b)};
    }
    return all.l > all.r ? Box{} : all;
}

// --------------------------------------------------------------------------------------- shapes of a path ---

// An arc of an oval; degrees, clockwise from three o'clock.
void addArc(G::Path& p, const Box& oval, float start, float sweep, bool move) {
    const float cx = (oval.l + oval.r) / 2, cy = (oval.t + oval.b) / 2, rx = (oval.r - oval.l) / 2, ry = (oval.b - oval.t) / 2;
    const int steps = std::clamp(int(std::fabs(sweep) * kPi / 180 * std::max({rx, ry, 1.f}) / 2) + int(std::fabs(sweep) / 12) + 2, 2, 720);
    for (int i = 0; i <= steps; ++i) {
        const float angle = (start + sweep * float(i) / float(steps)) * kPi / 180;
        const G::Point at{cx + rx * std::cos(angle), cy + ry * std::sin(angle)};
        if (i == 0 && (move || !p.hasCurrent)) p.moveTo(at); else p.lineTo(at);
    }
}
void addOval(G::Path& p, const Box& oval, int direction) { addArc(p, oval, 0, direction ? -360.f : 360.f, true), p.close(); }
void addRoundRect(G::Path& p, const Box& b, const std::array<float, 8>& radii, int direction) {   // x and y: top left, top right, bottom right, bottom left
    G::Path one;
    const float w = b.r - b.l, h = b.b - b.t;
    const auto corner = [&](size_t i, float cx, float cy, float start) {
        const float rx = std::clamp(radii[i], 0.f, w / 2), ry = std::clamp(radii[i + 1], 0.f, h / 2);
        const float x = cx < .5f ? b.l + rx : b.r - rx, y = cy < .5f ? b.t + ry : b.b - ry;
        if (rx > 0 && ry > 0) addArc(one, {x - rx, y - ry, x + rx, y + ry}, start, 90, false);
        else if (one.hasCurrent) one.lineTo({cx < .5f ? b.l : b.r, cy < .5f ? b.t : b.b});
        else one.moveTo({cx < .5f ? b.l : b.r, cy < .5f ? b.t : b.b});
    };
    corner(0, 0, 0, 180), corner(2, 1, 0, 270), corner(4, 1, 1, 0), corner(6, 0, 1, 90);
    one.close();
    if (direction) one = one.reversed();
    p.subpaths.insert(p.subpaths.end(), one.subpaths.begin(), one.subpaths.end()), p.closed.insert(p.closed.end(), one.closed.begin(), one.closed.end());
    p.current = p.start = one.start, p.hasCurrent = true;
}

// --------------------------------------------------------------------------------------------- nine patches ---

struct Patch {
    std::vector<int32_t> xs, ys;
    std::vector<uint32_t> colors;
    int32_t padding[4] = {};
    static std::optional<Patch> read(std::span<const uint8_t> c) {
        const auto word = [&](size_t at) { uint32_t v; std::memcpy(&v, c.data() + at, 4); return v; };
        if (c.size() < 32) return std::nullopt;
        const size_t nx = c[1], ny = c[2], nc = c[3];
        if (c.size() < 32 + (nx + ny + nc) * 4 || nx % 2 || ny % 2) return std::nullopt;
        Patch p;
        for (size_t i = 0; i < 4; ++i) p.padding[i] = int32_t(word(12 + i * 4));
        for (size_t i = 0; i < nx; ++i) p.xs.push_back(int32_t(word(32 + i * 4)));
        for (size_t i = 0; i < ny; ++i) p.ys.push_back(int32_t(word(32 + (nx + i) * 4)));
        for (size_t i = 0; i < nc; ++i) p.colors.push_back(word(32 + (nx + ny + i) * 4));
        return p;
    }
    std::vector<uint8_t> write() const {
        std::vector<uint8_t> c(32 + (xs.size() + ys.size() + colors.size()) * 4);
        c[0] = 1, c[1] = uint8_t(xs.size()), c[2] = uint8_t(ys.size()), c[3] = uint8_t(colors.size());
        const auto word = [&](size_t at, uint32_t v) { std::memcpy(c.data() + at, &v, 4); };
        for (size_t i = 0; i < 4; ++i) word(12 + i * 4, uint32_t(padding[i]));
        size_t at = 32;
        for (const int32_t v : xs) word(at, uint32_t(v)), at += 4;
        for (const int32_t v : ys) word(at, uint32_t(v)), at += 4;
        for (const uint32_t v : colors) word(at, v), at += 4;
        return c;
    }
};
// Where each edge of a row of parts comes to lie: parts 1, 3, 5... stretch, the others keep their size if there is room.
std::vector<float> stretched(const std::vector<int32_t>& cuts, int size, float from, float to, float scale) {
    std::vector<int32_t> at{0};
    at.insert(at.end(), cuts.begin(), cuts.end()), at.push_back(size);
    float fixed = 0, loose = 0;
    for (size_t i = 0; i + 1 < at.size(); ++i) (i % 2 ? loose : fixed) += float(at[i + 1] - at[i]);
    const float room = to - from, fixedScale = fixed * scale > room && fixed > 0 ? room / fixed : scale, looseScale = loose > 0 ? std::max(0.f, room - fixed * fixedScale) / loose : 0;
    std::vector<float> out{from};
    for (size_t i = 0; i + 1 < at.size(); ++i) out.push_back(out.back() + float(at[i + 1] - at[i]) * (i % 2 ? looseScale : fixedScale));
    out.back() = to;
    return out;
}
void drawPatch(Board& board, const Picture& picture, const Patch& patch, const Box& place, const PaintThing* given, float scale) {
    const PaintThing plain, &base = given ? *given : plain;
    PaintThing paint = base;
    paint.flags = (paint.flags | PaintThing::Smooth) & ~uint32_t(PaintThing::AntiAlias);
    const int w = picture.image->width, h = picture.image->height;
    const auto xs = stretched(patch.xs, w, place.l, place.r, scale), ys = stretched(patch.ys, h, place.t, place.b, scale);
    std::vector<int32_t> px{0}, py{0};
    px.insert(px.end(), patch.xs.begin(), patch.xs.end()), px.push_back(w), py.insert(py.end(), patch.ys.begin(), patch.ys.end()), py.push_back(h);
    size_t number = 0;
    for (size_t j = 0; j + 1 < py.size(); ++j)
        for (size_t i = 0; i + 1 < px.size(); ++i) {
            if (px[i] == px[i + 1] || py[j] == py[j + 1]) continue;
            const uint32_t color = number < patch.colors.size() ? patch.colors[number] : 1;
            ++number;
            const Box to{std::round(xs[i]), std::round(ys[j]), std::round(xs[i + 1]), std::round(ys[j + 1])};
            if (to.r <= to.l || to.b <= to.t || color == 0) continue;   // 0: nothing to see; 1: no one colour
            const Box part{float(px[i]), float(py[j]), float(px[i + 1]), float(py[j + 1])};
            board.drawPicture(picture, part, Mat::translate(to.l, to.t) * Mat::scale((to.r - to.l) / (part.r - part.l), (to.b - to.t) / (part.b - part.t)) * Mat::translate(-part.l, -part.t), paint);
        }
}

uint32_t argbAt(const Picture& p, int x, int y) {
    const uint8_t* at = p.image->rgba.data() + (size_t(y) * size_t(p.image->width) + size_t(x)) * 4;
    const uint32_t a = at[3];
    if (!a) return 0;
    const auto one = [&](uint8_t v) { return a == 255 ? uint32_t(v) : std::min(255u, (v * 255u + a / 2) / a); };
    return a << 24 | one(at[0]) << 16 | one(at[1]) << 8 | one(at[2]);
}
void setArgb(Picture& p, int x, int y, uint32_t c) {
    uint8_t* at = p.image->rgba.data() + (size_t(y) * size_t(p.image->width) + size_t(x)) * 4;
    const uint32_t a = p.alpha ? c >> 24 : 255;
    const auto one = [&](uint32_t v) { return uint8_t((v * a + 127) / 255); };
    at[0] = one(c >> 16 & 255), at[1] = one(c >> 8 & 255), at[2] = one(c & 255), at[3] = uint8_t(a);
}
// A Config with fewer bits keeps less of each colour.
void coarsen(Picture& p) {
    if (p.config == 6) return;
    for (size_t i = 0; i + 3 < p.image->rgba.size(); i += 4) {
        uint8_t* at = p.image->rgba.data() + i;
        if (p.config == 2) { at[0] = at[1] = at[2] = 0; continue; }
        const auto keep = [](uint8_t v, int bits) { const int k = v >> (8 - bits); return uint8_t(bits == 4 ? k * 17 : k << (8 - bits) | k >> (2 * bits - 8)); };
        if (p.config == 4) at[0] = keep(at[0], 5), at[1] = keep(at[1], 6), at[2] = keep(at[2], 5), at[3] = 255;
        else for (int c = 0; c < 4; ++c) at[c] = keep(at[c], 4);
    }
}
std::shared_ptr<Picture> blank(int w, int h, int config) {
    auto p = std::make_shared<Picture>();
    p->image = std::make_shared<G::Image>();
    p->image->width = w, p->image->height = h;
    p->image->rgba.resize(size_t(w) * size_t(h) * 4);
    p->config = config, p->alpha = config != 4;
    if (!p->alpha) for (size_t i = 3; i < p->image->rgba.size(); i += 4) p->image->rgba[i] = 255;
    return p;
}

} // namespace

// -------------------------------------------------------------------------------------- the native methods ---

std::vector<uint8_t> Picture::bytes() const {
    const size_t n = image->rgba.size() / 4;
    std::vector<uint8_t> out(n * size_t(pixelBytes()));
    for (size_t i = 0; i < n; ++i) {
        const uint8_t* p = image->rgba.data() + i * 4;
        if (config == 2) out[i] = p[3];
        else if (config == 6) std::memcpy(out.data() + i * 4, p, 4);
        else {
            const uint16_t v = config == 4 ? uint16_t((p[0] >> 3) << 11 | (p[1] >> 2) << 5 | p[2] >> 3) : uint16_t((p[0] >> 4) << 12 | (p[1] >> 4) << 8 | (p[2] >> 4) << 4 | p[3] >> 4);
            std::memcpy(out.data() + i * 2, &v, 2);
        }
    }
    return out;
}
void Picture::setBytes(std::span<const uint8_t> from) {
    const size_t n = std::min(image->rgba.size() / 4, from.size() / size_t(pixelBytes()));
    for (size_t i = 0; i < n; ++i) {
        uint8_t* p = image->rgba.data() + i * 4;
        if (config == 2) p[0] = p[1] = p[2] = 0, p[3] = from[i];
        else if (config == 6) std::memcpy(p, from.data() + i * 4, 4);
        else {
            uint16_t v;
            std::memcpy(&v, from.data() + i * 2, 2);
            const auto wide = [](int c, int bits) { return uint8_t(c * 255 / ((1 << bits) - 1)); };
            if (config == 4) p[0] = wide(v >> 11, 5), p[1] = wide(v >> 5 & 63, 6), p[2] = wide(v & 31, 5), p[3] = 255;
            else p[0] = wide(v >> 12, 4), p[1] = wide(v >> 8 & 15, 4), p[2] = wide(v >> 4 & 15, 4), p[3] = wide(v & 15, 4);
        }
    }
    ++generation;
}

Decoded decodePicture(std::span<const uint8_t> file) {
    Decoded out;
    out.image = G::decodeArt(file.data(), file.size());
    if (!out.image || file.size() < 12) return out;
    const auto starts = [&](std::string_view with, size_t at = 0) { return std::memcmp(file.data() + at, with.data(), with.size()) == 0; };
    out.mime = starts("\x89PNG") ? "image/png" : starts("\xFF\xD8") ? "image/jpeg" : starts("GIF8") ? "image/gif" : starts("WEBP", 8) ? "image/webp" : starts("BM") ? "image/bmp" : "";
    if (!starts("\x89PNG")) return out;
    const auto big = [&](size_t at) { return uint32_t(file[at]) << 24 | uint32_t(file[at + 1]) << 16 | uint32_t(file[at + 2]) << 8 | file[at + 3]; };
    for (size_t at = 8; at + 12 <= file.size();) {
        const size_t size = big(at), data = at + 8;
        if (size > file.size() - data) break;
        if (starts("IDAT", at + 4)) break;
        if (starts("npTc", at + 4) && size >= 32) {   // aapt wrote its numbers the other way round
            out.chunk.assign(file.begin() + ptrdiff_t(data), file.begin() + ptrdiff_t(data + size));
            out.chunk[0] = 1;
            for (size_t i = 12; i + 4 <= out.chunk.size(); i += 4) if (i != 28) std::reverse(out.chunk.begin() + ptrdiff_t(i), out.chunk.begin() + ptrdiff_t(i + 4));
            if (const auto patch = Patch::read(out.chunk)) std::copy(std::begin(patch->padding), std::end(patch->padding), out.padding);
            else out.chunk.clear();
            break;
        }
        at = data + size + 4;
    }
    return out;
}

namespace {

// Java objects as arguments of a native method: their type goes into its signature.
template <size_t N> struct Name { char16_t text[N]; constexpr Name(const char16_t (&t)[N]) { std::copy_n(t, N, text); } };
template <Name Type> struct Ref { uint32_t ref = 0; static std::u16string signature() { return Type.text; } explicit operator bool() const { return ref; } };
using IRect = Ref<u"Landroid/graphics/Rect;">;
using FRect = Ref<u"Landroid/graphics/RectF;">;
using Text = Ref<u"Ljava/lang/String;">;
using Chars = Ref<u"[C">;
using Ints = Ref<u"[I">;
using Floats = Ref<u"[F">;
using Shorts = Ref<u"[S">;
using Bytes = Ref<u"[B">;
using BitmapRef = Ref<u"Landroid/graphics/Bitmap;">;
using Options = Ref<u"Landroid/graphics/BitmapFactory$Options;">;

template <typename T> struct Java;
template <> struct Java<void> { static std::u16string signature() { return u"V"; } };
template <> struct Java<int32_t> { static std::u16string signature() { return u"I"; } static int32_t from(Value v) { return int32_t(uint32_t(v.bits)); } static Value to(int32_t v) { return {ValueKind::Word, uint32_t(v)}; } };
template <> struct Java<bool> { static std::u16string signature() { return u"Z"; } static bool from(Value v) { return v.bits & 1; } static Value to(bool v) { return {ValueKind::Word, v}; } };
template <> struct Java<float> { static std::u16string signature() { return u"F"; } static float from(Value v) { return std::bit_cast<float>(uint32_t(v.bits)); } static Value to(float v) { return {ValueKind::Word, std::bit_cast<uint32_t>(v)}; } };
template <Name T> struct Java<Ref<T>> { static std::u16string signature() { return T.text; } static Ref<T> from(Value v) { return {uint32_t(v.bits)}; } static Value to(Ref<T> v) { return {ValueKind::Reference, v.ref}; } };

} // namespace

struct Drawing::State {
    std::shared_mutex mutex;
    std::unordered_map<int32_t, std::shared_ptr<Thing>> things;
    int32_t next = 1;
    std::function<std::vector<uint8_t>(int32_t)> asset;
    int32_t add(std::shared_ptr<Thing> thing) {
        std::lock_guard lock(mutex);
        things[next] = std::move(thing);
        return next++;
    }
    template <typename T> std::shared_ptr<T> find(int32_t number) {
        std::shared_lock lock(mutex);
        const auto at = things.find(number);
        return at == things.end() ? nullptr : std::dynamic_pointer_cast<T>(at->second);
    }
    template <typename T> T& get(int32_t number) {   // kept alive by the table: nothing finalizes it while it is used
        std::shared_lock lock(mutex);
        const auto at = things.find(number);
        auto* thing = at == things.end() ? nullptr : dynamic_cast<T*>(at->second.get());
        if (!thing) raise(kNull);
        return *thing;
    }
    void drop(int32_t number) {
        std::lock_guard lock(mutex);
        things.erase(number);
    }

    // What a native method works with.
    struct Call {
        State& state;
        Machine& machine;
        uint32_t self;
        Heap& heap() const { return machine.heap(); }
        // Fields by class and name; where one lies is looked up once.
        int64_t place(const char16_t* type, const char16_t* name) const {
            {
                std::shared_lock lock(state.mutex);
                if (const auto known = state.fields.find({type, name}); known != state.fields.end()) return known->second;
            }
            const auto at = machine.fieldNumber(type, name);
            if (!at) raise(u"Ljava/lang/NoSuchFieldError;", name);
            std::lock_guard lock(state.mutex);
            return state.fields[{type, name}] = *at;
        }
        uint64_t read(const char16_t* type, const char16_t* name, uint32_t object) const {
            if (!object) raise(kNull);
            const auto v = machine.valueAt(object, place(type, name));
            return v ? v->bits : 0;
        }
        void write(const char16_t* type, const char16_t* name, uint32_t object, Value value) const {
            if (!object) raise(kNull);
            machine.setValueAt(object, place(type, name), value);
        }
        static constexpr const char16_t* kSides[4] = {u"left", u"top", u"right", u"bottom"};
        Box box(FRect r) const {
            float v[4];
            for (size_t i = 0; i < 4; ++i) v[i] = Java<float>::from({ValueKind::Word, read(u"Landroid/graphics/RectF;", kSides[i], r.ref)});
            return {v[0], v[1], v[2], v[3]};
        }
        RegionThing::R box(IRect r) const {
            int32_t v[4];
            for (size_t i = 0; i < 4; ++i) v[i] = int32_t(uint32_t(read(u"Landroid/graphics/Rect;", kSides[i], r.ref)));
            return {v[0], v[1], v[2], v[3]};
        }
        void set(FRect r, const Box& b) const {
            const float v[4] = {b.l, b.t, b.r, b.b};
            for (size_t i = 0; i < 4; ++i) write(u"Landroid/graphics/RectF;", kSides[i], r.ref, Java<float>::to(v[i]));
        }
        void set(IRect r, const RegionThing::R& b) const {
            const int32_t v[4] = {b.l, b.t, b.r, b.b};
            for (size_t i = 0; i < 4; ++i) write(u"Landroid/graphics/Rect;", kSides[i], r.ref, Java<int32_t>::to(v[i]));
        }
        template <typename T, typename R> std::vector<T> array(R a, int32_t from, int32_t count) const {
            if (!a) raise(kNull);
            if (from < 0 || count < 0 || int64_t(from) + count > heap().length(a.ref)) raise(kBounds);
            std::vector<T> out(static_cast<size_t>(count));
            for (int32_t i = 0; i < count; ++i) {
                const uint64_t bits = heap().element(a.ref, from + i).bits;
                if constexpr (std::is_same_v<T, float>) out[size_t(i)] = std::bit_cast<float>(uint32_t(bits));
                else out[size_t(i)] = T(bits);
            }
            return out;
        }
        template <typename T, typename R> std::vector<T> array(R a) const { return array<T>(a, 0, a ? int32_t(heap().length(a.ref)) : 0); }
        template <typename R> void set(R a, int32_t at, float v) const { heap().setElement(a.ref, at, Java<float>::to(v)); }
        std::u16string text(Text t, int32_t from, int32_t to) const {
            if (!t) raise(kNull);
            const auto& all = heap().string(t.ref);
            if (from < 0 || to < from || size_t(to) > all.size()) raise(u"Ljava/lang/IndexOutOfBoundsException;");
            return all.substr(size_t(from), size_t(to - from));
        }
        std::u16string text(Text t) const { return t ? heap().string(t.ref) : std::u16string(); }
        std::u16string text(Chars t, int32_t from, int32_t count) const {
            const auto all = array<char16_t>(t, from, count);
            return {all.begin(), all.end()};
        }
        PaintThing& paint() const { return state.get<PaintThing>(int32_t(uint32_t(read(u"Landroid/graphics/Paint;", u"mNativePaint", self)))); }
        Board& board() const { return state.get<Board>(int32_t(uint32_t(read(u"Landroid/graphics/Canvas;", u"mNativeCanvas", self)))); }
        RegionThing& region() const { return region(self); }
        RegionThing& region(uint32_t of) const { return state.get<RegionThing>(int32_t(uint32_t(read(u"Landroid/graphics/Region;", u"mNativeRegion", of)))); }
        PaintThing& paint(uint32_t object) const { return state.get<PaintThing>(int32_t(uint32_t(read(u"Landroid/graphics/Paint;", u"mNativePaint", object)))); }
        Picture& picture(int32_t number) const { return *state.get<PictureThing>(number).p; }
    };
    std::map<std::pair<const char16_t*, const char16_t*>, int64_t> fields;

    struct Key { std::u16string owner, name, signature; };
    struct View { std::u16string_view owner, name, signature; };
    struct Hash {
        using is_transparent = void;
        size_t operator()(const View& v) const { const std::hash<std::u16string_view> h; return h(v.owner) * 31 + h(v.name) * 7 + h(v.signature); }
        size_t operator()(const Key& k) const { return (*this)(View{k.owner, k.name, k.signature}); }
    };
    struct Same {
        using is_transparent = void;
        static View view(const Key& k) { return {k.owner, k.name, k.signature}; }
        static View view(const View& v) { return v; }
        bool operator()(const auto& a, const auto& b) const { const View x = view(a), y = view(b); return x.name == y.name && x.signature == y.signature && x.owner == y.owner; }
    };
    std::unordered_map<Key, std::function<Value(Call&, std::span<const Value>)>, Hash, Same> natives;

    template <typename R, typename F, typename... A> void onTyped(const char16_t* owner, const char16_t* name, F work, R (F::*)(Call&, A...) const) {
        std::u16string signature = u"(";
        ((signature += Java<A>::signature()), ...);
        natives[{std::u16string(u"Landroid/graphics/") + owner + u";", name, signature + u")" + Java<R>::signature()}] = [work](Call& c, std::span<const Value> args) -> Value {
            return [&]<size_t... I>(std::index_sequence<I...>) -> Value {
                if (args.size() != sizeof...(A)) raise(kArgument);
                if constexpr (std::is_void_v<R>) { work(c, Java<A>::from(args[I])...); return {ValueKind::Void}; }
                else return Java<R>::to(work(c, Java<A>::from(args[I])...));
            }(std::index_sequence_for<A...>{});
        };
    }
    template <typename F> void on(const char16_t* owner, const char16_t* name, F work) { onTyped(owner, name, work, &F::operator()); }

    void matrices();
    void paths();
    void paints();
    void canvases();
    void bitmaps(Drawing& drawing);
    void rest();
    void more();
};

using Call = Drawing::State::Call;

void Drawing::State::matrices() {
    const auto* M = u"Matrix";
    const auto m = [](Call& c, int32_t n) -> Mat& { return c.state.get<MatThing>(n).m; };
    on(M, u"native_create", [m](Call& c, int32_t from) { auto made = std::make_shared<MatThing>(); if (from) made->m = m(c, from); return c.state.add(made); });
    on(M, u"finalizer", [](Call& c, int32_t n) { c.state.drop(n); });
    on(M, u"native_isIdentity", [m](Call& c, int32_t n) { return m(c, n).v == Mat{}.v; });
    on(M, u"native_rectStaysRect", [m](Call& c, int32_t n) { const auto& v = m(c, n).v; return !v[6] && !v[7] && ((!v[1] && !v[3] && v[0] && v[4]) || (!v[0] && !v[4] && v[1] && v[3])); });
    on(M, u"native_reset", [m](Call& c, int32_t n) { m(c, n) = {}; });
    on(M, u"native_set", [m](Call& c, int32_t n, int32_t o) { m(c, n) = m(c, o); });
    on(M, u"native_setTranslate", [m](Call& c, int32_t n, float x, float y) { m(c, n) = Mat::translate(x, y); });
    on(M, u"native_setScale", [m](Call& c, int32_t n, float x, float y) { m(c, n) = Mat::scale(x, y); });
    on(M, u"native_setScale", [m](Call& c, int32_t n, float x, float y, float px, float py) { m(c, n) = Mat::scale(x, y).around(px, py); });
    on(M, u"native_setRotate", [m](Call& c, int32_t n, float d) { m(c, n) = Mat::rotate(d); });
    on(M, u"native_setRotate", [m](Call& c, int32_t n, float d, float px, float py) { m(c, n) = Mat::rotate(d).around(px, py); });
    on(M, u"native_setSinCos", [m](Call& c, int32_t n, float s, float k) { m(c, n) = Mat::sinCos(s, k); });
    on(M, u"native_setSinCos", [m](Call& c, int32_t n, float s, float k, float px, float py) { m(c, n) = Mat::sinCos(s, k).around(px, py); });
    on(M, u"native_setSkew", [m](Call& c, int32_t n, float x, float y) { m(c, n) = Mat::skew(x, y); });
    on(M, u"native_setSkew", [m](Call& c, int32_t n, float x, float y, float px, float py) { m(c, n) = Mat::skew(x, y).around(px, py); });
    on(M, u"native_setConcat", [m](Call& c, int32_t n, int32_t a, int32_t b) { const Mat both = m(c, a) * m(c, b); m(c, n) = both; return true; });
    for (const bool before : {true, false}) {
        const auto join = [before](Mat& to, const Mat& with) { to = before ? to * with : with * to; return true; };
        on(M, before ? u"native_preTranslate" : u"native_postTranslate", [m, join](Call& c, int32_t n, float x, float y) { return join(m(c, n), Mat::translate(x, y)); });
        on(M, before ? u"native_preScale" : u"native_postScale", [m, join](Call& c, int32_t n, float x, float y) { return join(m(c, n), Mat::scale(x, y)); });
        on(M, before ? u"native_preScale" : u"native_postScale", [m, join](Call& c, int32_t n, float x, float y, float px, float py) { return join(m(c, n), Mat::scale(x, y).around(px, py)); });
        on(M, before ? u"native_preRotate" : u"native_postRotate", [m, join](Call& c, int32_t n, float d) { return join(m(c, n), Mat::rotate(d)); });
        on(M, before ? u"native_preRotate" : u"native_postRotate", [m, join](Call& c, int32_t n, float d, float px, float py) { return join(m(c, n), Mat::rotate(d).around(px, py)); });
        on(M, before ? u"native_preSkew" : u"native_postSkew", [m, join](Call& c, int32_t n, float x, float y) { return join(m(c, n), Mat::skew(x, y)); });
        on(M, before ? u"native_preSkew" : u"native_postSkew", [m, join](Call& c, int32_t n, float x, float y, float px, float py) { return join(m(c, n), Mat::skew(x, y).around(px, py)); });
        on(M, before ? u"native_preConcat" : u"native_postConcat", [m, join](Call& c, int32_t n, int32_t o) { const Mat with = m(c, o); return join(m(c, n), with); });
    }
    on(M, u"native_setRectToRect", [m](Call& c, int32_t n, FRect from, FRect to, int32_t fit) {   // 0 fill, 1 start, 2 center, 3 end
        const Box s = c.box(from), d = c.box(to);
        if (s.r <= s.l || s.b <= s.t) { m(c, n) = {}; return false; }
        if (d.r <= d.l || d.b <= d.t) { m(c, n) = Mat{{0, 0, 0, 0, 0, 0, 0, 0, 1}}; return true; }
        float sx = (d.r - d.l) / (s.r - s.l), sy = (d.b - d.t) / (s.b - s.t), tx = d.l, ty = d.t;
        if (fit) {
            const float k = std::min(sx, sy);
            const float over = sx > sy ? (d.r - d.l) - (s.r - s.l) * k : (d.b - d.t) - (s.b - s.t) * k, part = fit == 1 ? 0 : fit == 2 ? over / 2 : over;
            (sx > sy ? tx : ty) += part;
            sx = sy = k;
        }
        m(c, n) = Mat::translate(tx - s.l * sx, ty - s.t * sy) * Mat::scale(sx, sy);
        return true;
    });
    on(M, u"native_setPolyToPoly", [m](Call& c, int32_t n, Floats src, int32_t si, Floats dst, int32_t di, int32_t count) {
        if (count < 0 || count > 4) raise(kArgument);
        const auto s = c.array<float>(src, si, count * 2), d = c.array<float>(dst, di, count * 2);
        // The square (0,0) (0,1) (1,1) (1,0) to these points, for both; fewer points leave less to find out.
        const auto basis = [&](const std::vector<float>& p) -> std::optional<Mat> {
            if (count == 0) return Mat{};
            if (count == 1) return Mat::translate(p[0], p[1]);
            const float ax = p[2] - p[0], ay = p[3] - p[1];
            if (count == 2) return Mat{{ax, -ay, p[0], ay, ax, p[1], 0, 0, 1}};
            if (count == 3) return Mat{{ax, p[4] - p[0], p[0], ay, p[5] - p[1], p[1], 0, 0, 1}};
            const float x0 = p[0], y0 = p[1], x1 = p[2], y1 = p[3], x2 = p[4], y2 = p[5], x3 = p[6], y3 = p[7];
            const float dx1 = x1 - x2, dx2 = x3 - x2, dy1 = y1 - y2, dy2 = y3 - y2, sx = x0 - x1 + x2 - x3, sy = y0 - y1 + y2 - y3, det = dx1 * dy2 - dx2 * dy1;
            if (std::fabs(det) < 1e-12f) return std::nullopt;
            const float g = (sx * dy2 - dx2 * sy) / det, h = (dx1 * sy - sx * dy1) / det;
            return Mat{{x1 - x0 + g * x1, x3 - x0 + h * x3, x0, y1 - y0 + g * y1, y3 - y0 + h * y3, y0, g, h, 1}};
        };
        const auto a = basis(s), b = basis(d);
        const auto back = a ? a->inverse() : std::nullopt;
        if (!back || !b) return false;
        Mat all = *b * *back;
        if (all.v[8]) for (auto& v : all.v) v /= Mat(all).v[8];
        m(c, n) = all;
        return true;
    });
    on(M, u"native_invert", [m](Call& c, int32_t n, int32_t to) { const auto back = m(c, n).inverse(); if (back && to) m(c, to) = *back; return back.has_value(); });
    on(M, u"native_mapPoints", [m](Call& c, int32_t n, Floats dst, int32_t di, Floats src, int32_t si, int32_t count, bool points) {
        const auto s = c.array<float>(src, si, count * 2);
        if (!dst) raise(kNull);
        if (di < 0 || int64_t(di) + int64_t(count) * 2 > c.heap().length(dst.ref)) raise(kBounds);
        const Mat& by = m(c, n);
        const G::Point zero = points ? G::Point{} : by.map(0, 0);
        for (int32_t i = 0; i < count; ++i) {
            const auto p = by.map(s[size_t(i) * 2], s[size_t(i) * 2 + 1]);
            c.set(dst, di + i * 2, p.x - zero.x), c.set(dst, di + i * 2 + 1, p.y - zero.y);
        }
    });
    on(M, u"native_mapRect", [m](Call& c, int32_t n, FRect dst, FRect src) {
        const Mat& by = m(c, n);
        c.set(dst, Board::mapped(by, c.box(src)));
        return by.upright() || (by.v[0] == 0 && by.v[4] == 0);
    });
    on(M, u"native_mapRadius", [m](Call& c, int32_t n, float r) {
        const auto& v = m(c, n).v;
        return std::sqrt(std::hypot(v[0] * r, v[3] * r) * std::hypot(v[1] * r, v[4] * r));
    });
    on(M, u"native_getValues", [m](Call& c, int32_t n, Floats to) { if (!to || c.heap().length(to.ref) < 9) raise(kBounds); for (int32_t i = 0; i < 9; ++i) c.set(to, i, m(c, n).v[size_t(i)]); });
    on(M, u"native_setValues", [m](Call& c, int32_t n, Floats from) { const auto v = c.array<float>(from, 0, 9); std::copy(v.begin(), v.end(), m(c, n).v.begin()); });
    on(M, u"native_equals", [m](Call& c, int32_t a, int32_t b) { return m(c, a).v == m(c, b).v; });
}

void Drawing::State::paths() {
    const auto* P = u"Path";
    const auto p = [](Call& c, int32_t n) -> PathThing& { return c.state.get<PathThing>(n); };
    on(P, u"init1", [](Call& c) { return c.state.add(std::make_shared<PathThing>()); });
    on(P, u"init2", [p](Call& c, int32_t o) { auto made = std::make_shared<PathThing>(); if (o) made->p = p(c, o).p, made->fill = p(c, o).fill; return c.state.add(made); });
    on(P, u"finalizer", [](Call& c, int32_t n) { c.state.drop(n); });
    for (const auto* name : {u"native_reset", u"native_rewind"}) on(P, name, [p](Call& c, int32_t n) { p(c, n).p = {}; });
    on(P, u"native_set", [p](Call& c, int32_t n, int32_t o) { const auto& from = p(c, o); auto& to = p(c, n); to.p = G::Path(from.p), to.fill = from.fill; });
    on(P, u"native_getFillType", [p](Call& c, int32_t n) { return int32_t(p(c, n).fill); });
    on(P, u"native_setFillType", [p](Call& c, int32_t n, int32_t f) { p(c, n).fill = f & 3; });
    on(P, u"native_isEmpty", [p](Call& c, int32_t n) { return p(c, n).p.empty(); });
    on(P, u"native_isRect", [p](Call& c, int32_t n, FRect to) {
        const auto& path = p(c, n).p;
        if (path.subpaths.size() != 1) return false;
        auto q = path.subpaths[0];
        if (q.size() == 5 && q[0].x == q[4].x && q[0].y == q[4].y) q.pop_back();
        const bool is = q.size() == 4 && ((q[0].y == q[1].y && q[1].x == q[2].x && q[2].y == q[3].y && q[3].x == q[0].x) || (q[0].x == q[1].x && q[1].y == q[2].y && q[2].x == q[3].x && q[3].y == q[0].y));
        if (is && to) c.set(to, boxOf(path.bounds()));
        return is;
    });
    on(P, u"native_computeBounds", [p](Call& c, int32_t n, FRect to) { const auto& path = p(c, n).p; c.set(to, path.empty() ? Box{} : boxOf(path.bounds())); });
    on(P, u"native_incReserve", [](Call&, int32_t, int32_t) {});
    for (const bool by : {false, true}) {   // the second kind counts from where the pen is
        const auto from = [by](const G::Path& path) { return by ? path.hasCurrent ? path.current : G::Point{} : G::Point{}; };
        on(P, by ? u"native_rMoveTo" : u"native_moveTo", [p, from](Call& c, int32_t n, float x, float y) { auto& path = p(c, n).p; const auto o = from(path); path.moveTo({o.x + x, o.y + y}); });
        on(P, by ? u"native_rLineTo" : u"native_lineTo", [p, from](Call& c, int32_t n, float x, float y) { auto& path = p(c, n).p; const auto o = from(path); if (!path.hasCurrent) path.moveTo({}); path.lineTo({o.x + x, o.y + y}); });
        on(P, by ? u"native_rQuadTo" : u"native_quadTo", [p, from](Call& c, int32_t n, float x1, float y1, float x2, float y2) {
            auto& path = p(c, n).p;
            const auto o = from(path);
            if (!path.hasCurrent) path.moveTo({});
            path.quadTo({o.x + x1, o.y + y1}, {o.x + x2, o.y + y2});
        });
        on(P, by ? u"native_rCubicTo" : u"native_cubicTo", [p, from](Call& c, int32_t n, float x1, float y1, float x2, float y2, float x3, float y3) {
            auto& path = p(c, n).p;
            const auto o = from(path);
            if (!path.hasCurrent) path.moveTo({});
            path.cubicTo({o.x + x1, o.y + y1}, {o.x + x2, o.y + y2}, {o.x + x3, o.y + y3});
        });
    }
    on(P, u"native_arcTo", [p](Call& c, int32_t n, FRect oval, float start, float sweep, bool move) { addArc(p(c, n).p, c.box(oval), start, sweep, move); });
    on(P, u"native_close", [p](Call& c, int32_t n) { p(c, n).p.close(); });
    const auto rect = [](G::Path& path, const Box& b, int direction) {
        path.moveTo({b.l, b.t});
        if (direction) path.lineTo({b.l, b.b}), path.lineTo({b.r, b.b}), path.lineTo({b.r, b.t});
        else path.lineTo({b.r, b.t}), path.lineTo({b.r, b.b}), path.lineTo({b.l, b.b});
        path.close();
    };
    on(P, u"native_addRect", [p, rect](Call& c, int32_t n, FRect r, int32_t d) { rect(p(c, n).p, c.box(r), d); });
    on(P, u"native_addRect", [p, rect](Call& c, int32_t n, float l, float t, float r, float b, int32_t d) { rect(p(c, n).p, {l, t, r, b}, d); });
    on(P, u"native_addOval", [p](Call& c, int32_t n, FRect r, int32_t d) { addOval(p(c, n).p, c.box(r), d); });
    on(P, u"native_addCircle", [p](Call& c, int32_t n, float x, float y, float r, int32_t d) { if (r > 0) addOval(p(c, n).p, {x - r, y - r, x + r, y + r}, d); });
    on(P, u"native_addArc", [p](Call& c, int32_t n, FRect r, float start, float sweep) { addArc(p(c, n).p, c.box(r), start, sweep, true); });
    on(P, u"native_addRoundRect", [p](Call& c, int32_t n, FRect r, float x, float y, int32_t d) { addRoundRect(p(c, n).p, c.box(r), {x, y, x, y, x, y, x, y}, d); });
    on(P, u"native_addRoundRect", [p](Call& c, int32_t n, FRect r, Floats radii, int32_t d) {
        const auto all = c.array<float>(radii, 0, 8);
        std::array<float, 8> eight;
        std::copy(all.begin(), all.end(), eight.begin());
        addRoundRect(p(c, n).p, c.box(r), eight, d);
    });
    const auto more = [p](Call& c, int32_t n, int32_t o, const Mat& by) {
        const G::Path other = by.map(p(c, o).p);
        auto& path = p(c, n).p;
        path.subpaths.insert(path.subpaths.end(), other.subpaths.begin(), other.subpaths.end()), path.closed.insert(path.closed.end(), other.closed.begin(), other.closed.end());
        if (other.hasCurrent) path.current = other.current, path.start = other.start, path.hasCurrent = true;
    };
    on(P, u"native_addPath", [more](Call& c, int32_t n, int32_t o, float x, float y) { more(c, n, o, Mat::translate(x, y)); });
    on(P, u"native_addPath", [more](Call& c, int32_t n, int32_t o) { more(c, n, o, {}); });
    on(P, u"native_addPath", [more](Call& c, int32_t n, int32_t o, int32_t by) { more(c, n, o, c.state.get<MatThing>(by).m); });
    const auto change = [p](Call& c, int32_t n, const Mat& by, int32_t to) { auto& from = p(c, n); G::Path made = by.map(from.p); auto& out = to ? p(c, to) : from; out.fill = from.fill, out.p = std::move(made); };
    on(P, u"native_offset", [change](Call& c, int32_t n, float x, float y, int32_t to) { change(c, n, Mat::translate(x, y), to); });
    on(P, u"native_offset", [change](Call& c, int32_t n, float x, float y) { change(c, n, Mat::translate(x, y), 0); });
    on(P, u"native_transform", [change](Call& c, int32_t n, int32_t by, int32_t to) { change(c, n, c.state.get<MatThing>(by).m, to); });
    on(P, u"native_transform", [change](Call& c, int32_t n, int32_t by) { change(c, n, c.state.get<MatThing>(by).m, 0); });
    on(P, u"native_setLastPoint", [p](Call& c, int32_t n, float x, float y) {
        auto& path = p(c, n).p;
        if (path.empty()) return path.moveTo({x, y});
        path.subpaths.back().back() = path.current = {x, y};
    });

    const auto* L = u"PathMeasure";
    const auto l = [](Call& c, int32_t n) -> PathMeasureThing& { return c.state.get<PathMeasureThing>(n); };
    on(L, u"native_create", [p](Call& c, int32_t path, bool close) { auto made = std::make_shared<PathMeasureThing>(); made->set(path ? &p(c, path).p : nullptr, close); return c.state.add(made); });
    on(L, u"native_setPath", [l, p](Call& c, int32_t n, int32_t path, bool close) { l(c, n).set(path ? &p(c, path).p : nullptr, close); });
    on(L, u"native_getLength", [l](Call& c, int32_t n) { return l(c, n).length(); });
    on(L, u"native_getPosTan", [l](Call& c, int32_t n, float distance, Floats pos, Floats tan) {
        auto& measure = l(c, n);
        if (measure.length() <= 0) return false;
        const auto [at, way] = measure.place(distance);
        if (pos) c.set(pos, 0, at.x), c.set(pos, 1, at.y);
        if (tan) c.set(tan, 0, way.x), c.set(tan, 1, way.y);
        return true;
    });
    on(L, u"native_getMatrix", [l](Call& c, int32_t n, float distance, int32_t to, int32_t flags) {
        auto& measure = l(c, n);
        if (measure.length() <= 0) return false;
        const auto [at, way] = measure.place(distance);
        Mat m;
        if (flags & 2) m = Mat::sinCos(way.y, way.x);
        if (flags & 1) m = Mat::translate(at.x, at.y) * m;
        c.state.get<MatThing>(to).m = m;
        return true;
    });
    on(L, u"native_getSegment", [l, p](Call& c, int32_t n, float from, float to, int32_t path, bool move) {
        auto& measure = l(c, n);
        from = std::max(from, 0.f), to = std::min(to, measure.length());
        if (from >= to) return false;
        Board::segment(measure, from, to, p(c, path).p, move);
        return true;
    });
    on(L, u"native_isClosed", [l](Call& c, int32_t n) { auto& m = l(c, n); return m.now < m.parts.size() && m.parts[m.now].closed; });
    on(L, u"native_nextContour", [l](Call& c, int32_t n) { auto& m = l(c, n); if (m.now < m.parts.size()) ++m.now; return m.now < m.parts.size(); });
    on(L, u"native_destroy", [](Call& c, int32_t n) { c.state.drop(n); });
}

void Drawing::State::paints() {
    const auto* P = u"Paint";
    const auto p = [](Call& c, int32_t n) -> PaintThing& { return c.state.get<PaintThing>(n); };
    on(P, u"native_init", [](Call& c) { return c.state.add(std::make_shared<PaintThing>()); });
    on(P, u"native_initWithPaint", [p](Call& c, int32_t o) { return c.state.add(std::make_shared<PaintThing>(p(c, o))); });
    on(P, u"native_reset", [p](Call& c, int32_t n) { p(c, n) = {}; });
    on(P, u"native_set", [p](Call& c, int32_t n, int32_t o) { const PaintThing from = p(c, o); p(c, n) = from; });
    on(P, u"finalizer", [](Call& c, int32_t n) { c.state.drop(n); });
    on(P, u"getFlags", [](Call& c) { return int32_t(c.paint().flags); });
    on(P, u"setFlags", [](Call& c, int32_t f) { c.paint().flags = uint32_t(f); });
    on(P, u"getHinting", [](Call& c) { return int32_t(c.paint().hinting); });
    on(P, u"setHinting", [](Call& c, int32_t h) { c.paint().hinting = h; });
    for (const auto& [name, flag] : {std::pair{u"setAntiAlias", 1u}, {u"setDither", 4u}, {u"setLinearText", 64u}, {u"setSubpixelText", 128u}, {u"setUnderlineText", 8u}, {u"setStrikeThruText", 16u}, {u"setFakeBoldText", 32u}, {u"setFilterBitmap", 2u}})
        on(P, name, [flag = flag](Call& c, bool yes) { auto& f = c.paint().flags; f = yes ? f | flag : f & ~flag; });
    on(P, u"getColor", [](Call& c) { return int32_t(c.paint().color); });
    on(P, u"setColor", [](Call& c, int32_t v) { c.paint().color = uint32_t(v); });
    on(P, u"getAlpha", [](Call& c) { return int32_t(c.paint().color >> 24); });
    on(P, u"setAlpha", [](Call& c, int32_t a) { auto& v = c.paint().color; v = (v & 0xFFFFFF) | uint32_t(a & 255) << 24; });
    for (const auto& [get, set, field] : {std::tuple{u"getStrokeWidth", u"setStrokeWidth", &PaintThing::width}, {u"getStrokeMiter", u"setStrokeMiter", &PaintThing::miter}, {u"getTextSize", u"setTextSize", &PaintThing::textSize},
                                          {u"getTextScaleX", u"setTextScaleX", &PaintThing::scaleX}, {u"getTextSkewX", u"setTextSkewX", &PaintThing::skewX}}) {
        on(P, get, [field = field](Call& c) { return c.paint().*field; });
        on(P, set, [field = field](Call& c, float v) { c.paint().*field = v; });
    }
    for (const auto& [get, set, field] : {std::tuple{u"native_getStyle", u"native_setStyle", &PaintThing::style}, {u"native_getStrokeCap", u"native_setStrokeCap", &PaintThing::cap}, {u"native_getStrokeJoin", u"native_setStrokeJoin", &PaintThing::join},
                                          {u"native_getTextAlign", u"native_setTextAlign", &PaintThing::align}}) {
        on(P, get, [p, field = field](Call& c, int32_t n) { return int32_t(p(c, n).*field); });
        on(P, set, [p, field = field](Call& c, int32_t n, int32_t v) { p(c, n).*field = v; });
    }
    on(P, u"nSetShadowLayer", [](Call& c, float radius, float dx, float dy, int32_t color) { auto& q = c.paint(); q.shadowBlur = radius, q.shadowX = dx, q.shadowY = dy, q.shadowColor = radius > 0 ? uint32_t(color) : 0; });
    on(P, u"native_getFillPath", [p](Call& c, int32_t n, int32_t src, int32_t dst) {
        const auto& paint = p(c, n);
        const auto from = c.state.get<PathThing>(src);
        auto& to = c.state.get<PathThing>(dst);
        if (paint.style == 0) { to.p = paint.effect ? Board::filled(from.p, *paint.effect) : from.p; return true; }
        Board plain;
        to.p = plain.edge(from.p, paint);
        return paint.width > 0;
    });
    on(P, u"native_setShader", [p](Call& c, int32_t n, int32_t v) { p(c, n).shader = c.state.find<ShaderThing>(v); return v; });
    on(P, u"native_setColorFilter", [p](Call& c, int32_t n, int32_t v) { p(c, n).filter = c.state.find<FilterThing>(v); return v; });
    on(P, u"native_setXfermode", [p](Call& c, int32_t n, int32_t v) { const auto mode = c.state.find<ModeThing>(v); p(c, n).mode = mode ? mode->mode : SrcOver; return v; });
    on(P, u"native_setPathEffect", [p](Call& c, int32_t n, int32_t v) { p(c, n).effect = c.state.find<EffectThing>(v); return v; });
    on(P, u"native_setMaskFilter", [p](Call& c, int32_t n, int32_t v) { p(c, n).blur = c.state.find<BlurThing>(v); return v; });
    on(P, u"native_setTypeface", [p](Call& c, int32_t n, int32_t v) { p(c, n).face = c.state.find<FaceThing>(v); return v; });
    on(P, u"native_setRasterizer", [](Call&, int32_t, int32_t v) { return v; });
    on(P, u"ascent", [](Call& c) { return metricsOf(c.paint()).ascent; });
    on(P, u"descent", [](Call& c) { return metricsOf(c.paint()).descent; });
    using FM = Ref<u"Landroid/graphics/Paint$FontMetrics;">;
    using FMI = Ref<u"Landroid/graphics/Paint$FontMetricsInt;">;
    on(P, u"getFontMetrics", [](Call& c, FM to) {
        const auto m = metricsOf(c.paint());
        if (to) for (const auto& [name, v] : {std::pair{u"top", m.top}, {u"ascent", m.ascent}, {u"descent", m.descent}, {u"bottom", m.bottom}, {u"leading", m.leading}}) c.write(u"Landroid/graphics/Paint$FontMetrics;", name, to.ref, Java<float>::to(v));
        return m.descent - m.ascent + m.leading;
    });
    on(P, u"getFontMetricsInt", [](Call& c, FMI to) {
        const auto m = metricsOf(c.paint());
        const auto ascent = int32_t(std::lround(m.ascent)), descent = int32_t(std::lround(m.descent)), leading = int32_t(std::lround(m.leading));
        if (to) for (const auto& [name, v] : {std::pair{u"top", int32_t(std::floor(m.top))}, {u"ascent", ascent}, {u"descent", descent}, {u"bottom", int32_t(std::ceil(m.bottom))}, {u"leading", leading}}) c.write(u"Landroid/graphics/Paint$FontMetricsInt;", name, to.ref, Java<int32_t>::to(v));
        return descent - ascent + leading;
    });
    on(P, u"native_measureText", [](Call& c, Chars t, int32_t i, int32_t n) { return widthOf(c.paint(), c.text(t, i, n)); });
    on(P, u"native_measureText", [](Call& c, Text t, int32_t i, int32_t j) { return widthOf(c.paint(), c.text(t, i, j)); });
    on(P, u"native_measureText", [](Call& c, Text t) { return widthOf(c.paint(), c.text(t)); });
    const auto fitting = [](Call& c, const std::u16string& text, bool forwards, float most, Floats measured) {
        auto all = letters(text);
        if (!forwards) std::reverse(all.begin(), all.end());
        float w = 0;
        int32_t n = 0;
        for (const auto& [letter, chars] : all) {
            const float next = widthOf(c.paint(), letter);
            if (w + next > most) break;
            w += next, n += chars;
        }
        if (measured && c.heap().length(measured.ref)) c.set(measured, 0, w);
        return n;
    };
    on(P, u"native_breakText", [fitting](Call& c, Chars t, int32_t i, int32_t n, float most, Floats measured) { return fitting(c, c.text(t, n < 0 ? i + n : i, std::abs(n)), n >= 0, most, measured); });
    on(P, u"native_breakText", [fitting](Call& c, Text t, bool forwards, float most, Floats measured) { return fitting(c, c.text(t), forwards, most, measured); });
    const auto widths = [](Call& c, const PaintThing& paint, const std::u16string& text, Floats to, int32_t at) {
        float all = 0;
        for (const auto& [letter, chars] : letters(text)) {
            const float w = widthOf(paint, letter);
            all += w;
            for (int i = 0; i < chars; ++i, ++at) if (to) c.set(to, at, i ? 0.f : w);
        }
        return all;
    };
    on(P, u"native_getTextWidths", [p, widths](Call& c, int32_t q, Chars t, int32_t i, int32_t n, Floats to) { widths(c, p(c, q), c.text(t, i, n), to, 0); return n; });
    on(P, u"native_getTextWidths", [p, widths](Call& c, int32_t q, Text t, int32_t i, int32_t j, Floats to) { widths(c, p(c, q), c.text(t, i, j), to, 0); return j - i; });
    on(P, u"native_getTextRunAdvances", [p, widths](Call& c, int32_t q, Chars t, int32_t i, int32_t n, int32_t, int32_t, int32_t, Floats to, int32_t at, int32_t) { return widths(c, p(c, q), c.text(t, i, n), to, at); });
    on(P, u"native_getTextRunAdvances", [p, widths](Call& c, int32_t q, Text t, int32_t i, int32_t j, int32_t, int32_t, int32_t, Floats to, int32_t at, int32_t) { return widths(c, p(c, q), c.text(t, i, j), to, at); });
    const auto cursor = [](const std::u16string& text, int32_t offset, int32_t how) {   // after, at or after, before, at or before, at
        const auto inside = [&](int32_t i) { return i > 0 && size_t(i) < text.size() && text[size_t(i)] >= 0xDC00 && text[size_t(i)] < 0xE000; };
        const auto size = int32_t(text.size());
        if (how == 0) { do ++offset; while (offset < size && inside(offset)); return std::min(offset, size); }
        if (how == 1) { while (offset < size && inside(offset)) ++offset; return offset; }
        if (how == 2) { do --offset; while (offset > 0 && inside(offset)); return std::max(offset, 0); }
        if (how == 3) { while (offset > 0 && inside(offset)) --offset; return offset; }
        return inside(offset) ? -1 : offset;
    };
    on(P, u"native_getTextRunCursor", [cursor](Call& c, int32_t, Chars t, int32_t from, int32_t n, int32_t, int32_t offset, int32_t how) { const int32_t at = cursor(c.text(t, from, n), offset - from, how); return at < 0 ? -1 : from + at; });
    on(P, u"native_getTextRunCursor", [cursor](Call& c, int32_t, Text t, int32_t from, int32_t to, int32_t, int32_t offset, int32_t how) { const int32_t at = cursor(c.text(t, from, to), offset - from, how); return at < 0 ? -1 : from + at; });
    const auto outline = [p](Call& c, int32_t q, const std::u16string& text, float x, float y, int32_t to) {
        const auto& paint = p(c, q);
        const float width = paint.align ? widthOf(paint, text) : 0;
        c.state.get<PathThing>(to).p = textPath(paint, text, x - (paint.align == 1 ? width / 2 : width), [&](float at, float, size_t) { return Mat::translate(at, y); }, [](char32_t, const Mat&) {});
    };
    on(P, u"native_getTextPath", [outline](Call& c, int32_t q, int32_t, Chars t, int32_t i, int32_t n, float x, float y, int32_t to) { outline(c, q, c.text(t, i, n), x, y, to); });
    on(P, u"native_getTextPath", [outline](Call& c, int32_t q, int32_t, Text t, int32_t i, int32_t j, float x, float y, int32_t to) { outline(c, q, c.text(t, i, j), x, y, to); });
    const auto bounds = [p](Call& c, int32_t q, const std::u16string& text, IRect to) {
        const Box b = textBounds(p(c, q), text);
        c.set(to, {int32_t(std::floor(b.l)), int32_t(std::floor(b.t)), int32_t(std::ceil(b.r)), int32_t(std::ceil(b.b))});
    };
    on(P, u"nativeGetStringBounds", [bounds](Call& c, int32_t q, Text t, int32_t i, int32_t j, IRect to) { bounds(c, q, c.text(t, i, j), to); });
    on(P, u"nativeGetCharArrayBounds", [bounds](Call& c, int32_t q, Chars t, int32_t i, int32_t n, IRect to) { bounds(c, q, c.text(t, i, n), to); });
}

void Drawing::State::canvases() {
    const auto* C = u"Canvas";
    const auto b = [](Call& c, int32_t n) -> Board& { return c.state.get<Board>(n); };
    const auto p = [](Call& c, int32_t n) -> const PaintThing& { static const PaintThing plain; return n ? c.state.get<PaintThing>(n) : plain; };
    using PaintRef = Ref<u"Landroid/graphics/Paint;">;
    on(C, u"initRaster", [](Call& c, int32_t bitmap) { auto made = std::make_shared<Board>(); made->onto(bitmap ? c.state.get<PictureThing>(bitmap).p : nullptr); return c.state.add(made); });
    on(C, u"finalizer", [](Call& c, int32_t n) { c.state.drop(n); });
    on(C, u"native_setBitmap", [b](Call& c, int32_t n, int32_t bitmap) { b(c, n).onto(bitmap ? c.state.get<PictureThing>(bitmap).p : nullptr); });
    on(C, u"freeCaches", [](Call&) {});
    on(C, u"isOpaque", [](Call& c) { const auto& t = c.board().target; return t && !t->alpha; });
    on(C, u"getWidth", [](Call& c) { const auto& t = c.board().target; return t ? int32_t(t->image->width) : 0; });
    on(C, u"getHeight", [](Call& c) { const auto& t = c.board().target; return t ? int32_t(t->image->height) : 0; });
    on(C, u"save", [](Call& c) { return int32_t(c.board().save()); });
    on(C, u"save", [](Call& c, int32_t) { return int32_t(c.board().save()); });
    on(C, u"restore", [](Call& c) { c.board().restore(); });
    on(C, u"getSaveCount", [](Call& c) { return int32_t(c.board().saved.size()) + 1; });
    on(C, u"restoreToCount", [](Call& c, int32_t n) { if (n < 1) raise(kArgument, u"Underflow in restoreToCount"); auto& board = c.board(); while (int32_t(board.saved.size()) + 1 > n) board.restore(); });
    on(C, u"translate", [](Call& c, float x, float y) { auto& m = c.board().m; m = m * Mat::translate(x, y); });
    on(C, u"scale", [](Call& c, float x, float y) { auto& m = c.board().m; m = m * Mat::scale(x, y); });
    on(C, u"rotate", [](Call& c, float d) { auto& m = c.board().m; m = m * Mat::rotate(d); });
    on(C, u"skew", [](Call& c, float x, float y) { auto& m = c.board().m; m = m * Mat::skew(x, y); });
    on(C, u"native_concat", [b](Call& c, int32_t n, int32_t by) { auto& m = b(c, n).m; m = m * c.state.get<MatThing>(by).m; });
    on(C, u"native_setMatrix", [b](Call& c, int32_t n, int32_t to) { b(c, n).m = to ? c.state.get<MatThing>(to).m : Mat{}; });
    on(C, u"native_getCTM", [b](Call& c, int32_t n, int32_t to) { c.state.get<MatThing>(to).m = b(c, n).m; });
    const auto whole = [](const RegionThing::R& r) { return Box{float(r.l), float(r.t), float(r.r), float(r.b)}; };
    on(C, u"clipRect", [](Call& c, FRect r) { return c.board().clipTo(Board::path(c.box(r)), false, 1); });
    on(C, u"clipRect", [whole](Call& c, IRect r) { return c.board().clipTo(Board::path(whole(c.box(r))), false, 1); });
    on(C, u"clipRect", [](Call& c, float l, float t, float r, float bottom) { return c.board().clipTo(Board::path({l, t, r, bottom}), false, 1); });
    on(C, u"clipRect", [](Call& c, int32_t l, int32_t t, int32_t r, int32_t bottom) { return c.board().clipTo(Board::path({float(l), float(t), float(r), float(bottom)}), false, 1); });
    on(C, u"native_clipRect", [b](Call& c, int32_t n, float l, float t, float r, float bottom, int32_t op) { return b(c, n).clipTo(Board::path({l, t, r, bottom}), false, op); });
    on(C, u"native_clipPath", [b](Call& c, int32_t n, int32_t path, int32_t op) { const auto& shape = c.state.get<PathThing>(path); return b(c, n).clipTo(shape.p, shape.fill & 1, op, shape.fill & 2); });
    on(C, u"native_clipRegion", [b, whole](Call& c, int32_t n, int32_t region, int32_t op) {   // in the screen's measure, whatever the matrix is
        G::Path all;
        for (const auto& r : c.state.get<RegionThing>(region).rects) all.addRect(rectOf(whole(r)));
        return b(c, n).clipDevice(all, false, op);
    });
    on(C, u"nativeSetDrawFilter", [b](Call& c, int32_t n, int32_t filter) { b(c, n).flags = c.state.find<FlagsThing>(filter); });
    on(C, u"native_getClipBounds", [b](Call& c, int32_t n, IRect to) {
        const auto box = b(c, n).clipBounds();
        if (to) c.set(to, box ? RegionThing::R{int32_t(std::floor(box->l)), int32_t(std::floor(box->t)), int32_t(std::ceil(box->r)), int32_t(std::ceil(box->b))} : RegionThing::R{0, 0, 0, 0});
        return box.has_value();
    });
    const auto away = [](Board& board, const Box& box) {
        const Box on = Board::mapped(board.m, box);
        return board.empty() || on.r <= float(board.clip.x0) || on.l >= float(board.clip.x1) || on.b <= float(board.clip.y0) || on.t >= float(board.clip.y1);
    };
    on(C, u"native_quickReject", [b, away](Call& c, int32_t n, FRect r, int32_t) { return away(b(c, n), c.box(r)); });
    on(C, u"native_quickReject", [b, away](Call& c, int32_t n, int32_t path, int32_t) { return away(b(c, n), boxOf(c.state.get<PathThing>(path).p.bounds())); });
    on(C, u"native_quickReject", [b, away](Call& c, int32_t n, float l, float t, float r, float bottom, int32_t) { return away(b(c, n), {l, t, r, bottom}); });
    const auto layer = [b](Call& c, int32_t n, const Box* bounds, const PaintThing& how, int32_t flags) { auto& board = b(c, n); return int32_t(board.saveLayer(bounds, how, flags)); };
    const auto faint = [](int32_t alpha) { PaintThing how; how.color = uint32_t(std::clamp(alpha, 0, 255)) << 24; return how; };
    on(C, u"native_saveLayer", [layer, p](Call& c, int32_t n, FRect r, int32_t paint, int32_t flags) { if (!r) return layer(c, n, nullptr, p(c, paint), flags); const Box box = c.box(r); return layer(c, n, &box, p(c, paint), flags); });
    on(C, u"native_saveLayer", [layer, p](Call& c, int32_t n, float l, float t, float r, float bottom, int32_t paint, int32_t flags) { const Box box{l, t, r, bottom}; return layer(c, n, &box, p(c, paint), flags); });
    on(C, u"native_saveLayerAlpha", [layer, faint](Call& c, int32_t n, FRect r, int32_t alpha, int32_t flags) { if (!r) return layer(c, n, nullptr, faint(alpha), flags); const Box box = c.box(r); return layer(c, n, &box, faint(alpha), flags); });
    on(C, u"native_saveLayerAlpha", [layer, faint](Call& c, int32_t n, float l, float t, float r, float bottom, int32_t alpha, int32_t flags) { const Box box{l, t, r, bottom}; return layer(c, n, &box, faint(alpha), flags); });

    const auto flood = [](Board& board, const PaintThing& how) { if (!board.empty()) board.paintOver(board.clip.x0, board.clip.y0, board.clip.x1, board.clip.y1, nullptr, how); };
    const auto color = [flood](Board& board, uint32_t argb, int mode) { PaintThing how; how.color = argb, how.mode = mode; flood(board, how); };
    on(C, u"native_drawRGB", [b, color](Call& c, int32_t n, int32_t r, int32_t g, int32_t blue) { color(b(c, n), 0xFF000000 | uint32_t(r & 255) << 16 | uint32_t(g & 255) << 8 | uint32_t(blue & 255), SrcOver); });
    on(C, u"native_drawARGB", [b, color](Call& c, int32_t n, int32_t a, int32_t r, int32_t g, int32_t blue) { color(b(c, n), uint32_t(a & 255) << 24 | uint32_t(r & 255) << 16 | uint32_t(g & 255) << 8 | uint32_t(blue & 255), SrcOver); });
    on(C, u"native_drawColor", [b, color](Call& c, int32_t n, int32_t v) { color(b(c, n), uint32_t(v), SrcOver); });
    on(C, u"native_drawColor", [b, color](Call& c, int32_t n, int32_t v, int32_t mode) { color(b(c, n), uint32_t(v), mode); });
    on(C, u"native_drawPaint", [b, p, flood](Call& c, int32_t n, int32_t paint) { flood(b(c, n), p(c, paint)); });

    const auto shape = [b, p](Call& c, int32_t n, int32_t paint, auto add) { PathThing path; add(path.p); if (!path.p.empty()) b(c, n).draw(path, p(c, paint)); };
    const auto line = [](Board& board, const PaintThing& paint, float x0, float y0, float x1, float y1) {
        PathThing path;
        path.p.moveTo({x0, y0}), path.p.lineTo({x1, y1});
        PaintThing how = paint;
        how.style = 1;
        board.draw(path, how);
    };
    on(C, u"native_drawLine", [b, p, line](Call& c, int32_t n, float x0, float y0, float x1, float y1, int32_t paint) { line(b(c, n), p(c, paint), x0, y0, x1, y1); });
    const auto rect = [b, p](Call& c, int32_t n, Box r, int32_t paint) {
        auto& board = b(c, n);
        if (r.l > r.r) std::swap(r.l, r.r);
        if (r.t > r.b) std::swap(r.t, r.b);
        PathThing path;
        path.p = Board::path(r);
        board.draw(path, p(c, paint));
    };
    on(C, u"native_drawRect", [rect](Call& c, int32_t n, FRect r, int32_t paint) { rect(c, n, c.box(r), paint); });
    on(C, u"native_drawRect", [rect](Call& c, int32_t n, float l, float t, float r, float bottom, int32_t paint) { rect(c, n, {l, t, r, bottom}, paint); });
    on(C, u"native_drawOval", [shape](Call& c, int32_t n, FRect r, int32_t paint) { const Box box = c.box(r); shape(c, n, paint, [&](G::Path& path) { addOval(path, box, 0); }); });
    on(C, u"native_drawCircle", [shape](Call& c, int32_t n, float x, float y, float r, int32_t paint) { shape(c, n, paint, [&](G::Path& path) { if (r > 0) addOval(path, {x - r, y - r, x + r, y + r}, 0); }); });
    on(C, u"native_drawArc", [shape](Call& c, int32_t n, FRect r, float start, float sweep, bool center, int32_t paint) {
        const Box box = c.box(r);
        shape(c, n, paint, [&](G::Path& path) {
            if (std::fabs(sweep) >= 360) return addOval(path, box, 0);
            if (center) path.moveTo({(box.l + box.r) / 2, (box.t + box.b) / 2});
            addArc(path, box, start, sweep, false);
            if (center) path.close();
        });
    });
    on(C, u"native_drawRoundRect", [shape](Call& c, int32_t n, FRect r, float x, float y, int32_t paint) { const Box box = c.box(r); shape(c, n, paint, [&](G::Path& path) { addRoundRect(path, box, {x, y, x, y, x, y, x, y}, 0); }); });
    on(C, u"native_drawPath", [b, p](Call& c, int32_t n, int32_t path, int32_t paint) { b(c, n).draw(c.state.get<PathThing>(path), p(c, paint)); });
    const auto dot = [](Board& board, const PaintThing& paint, float x, float y) {
        PaintThing how = paint;
        how.style = 0, how.effect = nullptr;
        PathThing path;
        const float half = paint.width / 2;
        if (paint.width <= 0) {   // one pixel
            const auto at = board.m.map(x, y);
            return board.fill(Board::path({std::floor(at.x), std::floor(at.y), std::floor(at.x) + 1, std::floor(at.y) + 1}), false, how);
        }
        if (paint.cap == 1) addOval(path.p, {x - half, y - half, x + half, y + half}, 0); else path.p = Board::path({x - half, y - half, x + half, y + half});
        board.draw(path, how);
    };
    on(C, u"drawPoint", [dot](Call& c, float x, float y, PaintRef paint) { dot(c.board(), c.paint(paint.ref), x, y); });
    on(C, u"drawPoints", [dot](Call& c, Floats points, int32_t from, int32_t count, PaintRef paint) { const auto all = c.array<float>(points, from, count); for (size_t i = 0; i + 1 < all.size(); i += 2) dot(c.board(), c.paint(paint.ref), all[i], all[i + 1]); });
    on(C, u"drawLines", [line](Call& c, Floats points, int32_t from, int32_t count, PaintRef paint) { const auto all = c.array<float>(points, from, count); for (size_t i = 0; i + 3 < all.size(); i += 4) line(c.board(), c.paint(paint.ref), all[i], all[i + 1], all[i + 2], all[i + 3]); });

    const auto smoother = [](const PaintThing& paint, bool smooth) { PaintThing how = paint; if (smooth) how.flags |= PaintThing::Smooth; return how; };
    const auto all = [](const Picture& picture) { return Box{0, 0, float(picture.image->width), float(picture.image->height)}; };
    on(C, u"native_drawBitmap", [b, p, smoother, all](Call& c, int32_t n, int32_t bitmap, float x, float y, int32_t paint, int32_t canvas, int32_t screen, int32_t own) {
        const auto& picture = c.picture(bitmap);
        const bool same = canvas == own || !canvas || !own;
        b(c, n).drawPicture(picture, all(picture), Mat::translate(x, y) * (same ? Mat{} : Mat::scale(float(canvas) / float(own), float(canvas) / float(own))), smoother(p(c, paint), !same || (screen && screen != own)));
    });
    const auto into = [b, p, smoother, all](Call& c, int32_t n, int32_t bitmap, IRect src, const Box& to, int32_t paint, int32_t screen, int32_t own) {
        const auto& picture = c.picture(bitmap);
        Box part = all(picture);
        if (src) { const auto r = c.box(src); part = {float(r.l), float(r.t), float(r.r), float(r.b)}; }
        if (part.r <= part.l || part.b <= part.t || to.r == to.l || to.b == to.t) return;
        b(c, n).drawPicture(picture, part, Mat::translate(to.l, to.t) * Mat::scale((to.r - to.l) / (part.r - part.l), (to.b - to.t) / (part.b - part.t)) * Mat::translate(-part.l, -part.t), smoother(p(c, paint), screen && screen != own));
    };
    on(C, u"native_drawBitmap", [into](Call& c, int32_t n, int32_t bitmap, IRect src, FRect dst, int32_t paint, int32_t screen, int32_t own) { into(c, n, bitmap, src, c.box(dst), paint, screen, own); });
    on(C, u"native_drawBitmap", [into, whole](Call& c, int32_t n, int32_t bitmap, IRect src, IRect dst, int32_t paint, int32_t screen, int32_t own) { into(c, n, bitmap, src, whole(c.box(dst)), paint, screen, own); });
    on(C, u"native_drawBitmap", [b, p, all](Call& c, int32_t n, Ints colors, int32_t from, int32_t stride, float x, float y, int32_t w, int32_t h, bool alpha, int32_t paint) {
        if (w <= 0 || h <= 0 || int64_t(w) * h > 1 << 26) return;
        const auto made = blank(w, h, alpha ? 6 : 4);
        made->config = 6;
        for (int32_t row = 0; row < h; ++row) { const auto line = c.array<uint32_t>(colors, from + row * stride, w); for (int32_t i = 0; i < w; ++i) setArgb(*made, i, row, line[size_t(i)]); }
        b(c, n).drawPicture(*made, all(*made), Mat::translate(x, y), p(c, paint));
    });
    on(C, u"nativeDrawBitmapMatrix", [b, p, all](Call& c, int32_t n, int32_t bitmap, int32_t m, int32_t paint) { const auto& picture = c.picture(bitmap); b(c, n).drawPicture(picture, all(picture), c.state.get<MatThing>(m).m, p(c, paint)); });

    const auto write = [b, p](Call& c, int32_t n, const std::u16string& text, float x, float y, int32_t paint) { drawText(b(c, n), p(c, paint), text, x, y); };
    on(C, u"native_drawText", [write](Call& c, int32_t n, Chars t, int32_t i, int32_t count, float x, float y, int32_t, int32_t paint) { write(c, n, c.text(t, i, count), x, y, paint); });
    on(C, u"native_drawText", [write](Call& c, int32_t n, Text t, int32_t i, int32_t j, float x, float y, int32_t, int32_t paint) { write(c, n, c.text(t, i, j), x, y, paint); });
    on(C, u"native_drawTextRun", [write](Call& c, int32_t n, Text t, int32_t i, int32_t j, int32_t, int32_t, float x, float y, int32_t, int32_t paint) { write(c, n, c.text(t, i, j), x, y, paint); });
    on(C, u"native_drawTextRun", [write](Call& c, int32_t n, Chars t, int32_t i, int32_t count, int32_t, int32_t, float x, float y, int32_t, int32_t paint) { write(c, n, c.text(t, i, count), x, y, paint); });
    const auto placed = [b, p](Call& c, int32_t n, const std::u16string& text, Floats pos, int32_t paint) {
        const auto where = c.array<float>(pos);
        auto& board = b(c, n);
        drawLetters(board, p(c, paint), textPath(p(c, paint), text, 0, [&](float, float, size_t i) { return 2 * i + 1 < where.size() ? Mat::translate(where[2 * i], where[2 * i + 1]) : Mat{}; }, hostLetter(board, p(c, paint))));
    };
    on(C, u"native_drawPosText", [placed](Call& c, int32_t n, Chars t, int32_t i, int32_t count, Floats pos, int32_t paint) { placed(c, n, c.text(t, i, count), pos, paint); });
    on(C, u"native_drawPosText", [placed](Call& c, int32_t n, Text t, Floats pos, int32_t paint) { placed(c, n, c.text(t), pos, paint); });
    const auto along = [b, p](Call& c, int32_t n, const std::u16string& text, int32_t path, float h, float v, int32_t paint) {
        const auto& how = p(c, paint);
        PathMeasureThing measure;
        measure.set(&c.state.get<PathThing>(path).p, false);
        if (measure.length() <= 0) return;
        const float width = widthOf(how, text), start = h + (how.align == 1 ? (measure.length() - width) / 2 : how.align == 2 ? measure.length() - width : 0);
        auto& board = b(c, n);
        drawLetters(board, how, textPath(how, text, start, [&](float x, float w, size_t) {
            const auto [at, way] = measure.place(x + w / 2);
            if (x + w / 2 < 0 || x + w / 2 > measure.length()) return Mat::scale(0, 0);
            return Mat::translate(at.x, at.y) * Mat::sinCos(way.y, way.x) * Mat::translate(-w / 2, v);
        }, hostLetter(board, how)));
    };
    on(C, u"native_drawTextOnPath", [along](Call& c, int32_t n, Chars t, int32_t i, int32_t count, int32_t path, float h, float v, int32_t, int32_t paint) { along(c, n, c.text(t, i, count), path, h, v, paint); });
    on(C, u"native_drawTextOnPath", [along](Call& c, int32_t n, Text t, int32_t path, float h, float v, int32_t, int32_t paint) { along(c, n, c.text(t), path, h, v, paint); });

    const auto* N = u"NinePatch";
    on(N, u"isNinePatchChunk", [](Call& c, Bytes chunk) { return chunk && Patch::read(c.array<uint8_t>(chunk)).has_value(); });
    on(N, u"validateNinePatchChunk", [](Call& c, int32_t, Bytes chunk) { if (!Patch::read(c.array<uint8_t>(chunk))) raise(u"Ljava/lang/RuntimeException;", u"Array too small for chunk."); });
    const auto patch = [b](Call& c, int32_t n, const Box& to, int32_t bitmap, Bytes chunk, int32_t paint, int32_t want, int32_t own) {
        if (const auto how = Patch::read(c.array<uint8_t>(chunk))) drawPatch(b(c, n), c.picture(bitmap), *how, to, paint ? &c.state.get<PaintThing>(paint) : nullptr, want && own ? float(want) / float(own) : 1);
    };
    on(N, u"nativeDraw", [patch](Call& c, int32_t n, FRect to, int32_t bitmap, Bytes chunk, int32_t paint, int32_t want, int32_t own) { patch(c, n, c.box(to), bitmap, chunk, paint, want, own); });
    on(N, u"nativeDraw", [patch, whole](Call& c, int32_t n, IRect to, int32_t bitmap, Bytes chunk, int32_t paint, int32_t want, int32_t own) { patch(c, n, whole(c.box(to)), bitmap, chunk, paint, want, own); });
    on(N, u"nativeGetTransparentRegion", [](Call&, int32_t, Bytes, IRect) { return 0; });   // none that is worth skipping
}

void Drawing::State::bitmaps(Drawing& drawing) {
    const auto* B = u"Bitmap";
    using Stream = Ref<u"Ljava/io/InputStream;">;
    const auto made = [&drawing](Call& c, std::shared_ptr<Picture> picture, bool isMutable, std::span<const uint8_t> chunk = {}) { return BitmapRef{drawing.newBitmap(c.machine, std::move(picture), isMutable, -1, chunk)}; };
    on(B, u"nativeCreate", [made](Call& c, Ints colors, int32_t from, int32_t stride, int32_t w, int32_t h, int32_t config, bool isMutable) {
        if (w <= 0 || h <= 0) raise(kArgument, u"width and height must be > 0");
        if (int64_t(w) * h > (64 << 20)) raise(u"Ljava/lang/OutOfMemoryError;", u"bitmap size exceeds VM budget");
        auto picture = blank(w, h, config);
        for (int32_t y = 0; colors && y < h; ++y) { const auto line = c.array<uint32_t>(colors, from + y * stride, w); for (int32_t x = 0; x < w; ++x) setArgb(*picture, x, y, line[size_t(x)]); }
        if (colors) coarsen(*picture);
        return made(c, std::move(picture), isMutable);
    });
    on(B, u"nativeCopy", [made](Call& c, int32_t n, int32_t config, bool isMutable) {
        const auto& from = c.picture(n);
        auto picture = std::make_shared<Picture>(from);
        picture->image = std::make_shared<G::Image>(*from.image);
        picture->config = config, picture->alpha = config != 4 && from.alpha;
        coarsen(*picture);
        return made(c, std::move(picture), isMutable);
    });
    for (const auto* name : {u"nativeDestructor", u"nativeRecycle"}) on(B, name, [](Call& c, int32_t n) { c.state.drop(n); });
    on(B, u"nativeErase", [](Call& c, int32_t n, int32_t color) { auto& p = c.picture(n); for (int y = 0; y < p.image->height; ++y) for (int x = 0; x < p.image->width; ++x) setArgb(p, x, y, uint32_t(color)); ++p.generation; });
    on(B, u"nativeWidth", [](Call& c, int32_t n) { return int32_t(c.picture(n).image->width); });
    on(B, u"nativeHeight", [](Call& c, int32_t n) { return int32_t(c.picture(n).image->height); });
    on(B, u"nativeRowBytes", [](Call& c, int32_t n) { const auto& p = c.picture(n); return int32_t(p.image->width) * p.pixelBytes(); });
    on(B, u"nativeConfig", [](Call& c, int32_t n) { return c.picture(n).config; });
    on(B, u"nativeHasAlpha", [](Call& c, int32_t n) { return c.picture(n).alpha; });
    on(B, u"nativeSetHasAlpha", [](Call& c, int32_t n, bool has) { auto& p = c.picture(n); if (p.config != 4) p.alpha = has; });
    on(B, u"nativeGenerationId", [](Call& c, int32_t n) { return int32_t(c.picture(n).generation); });
    on(B, u"nativePrepareToDraw", [](Call&, int32_t) {});
    on(B, u"nativeGetPixel", [](Call& c, int32_t n, int32_t x, int32_t y) { return int32_t(argbAt(c.picture(n), x, y)); });
    on(B, u"nativeSetPixel", [](Call& c, int32_t n, int32_t x, int32_t y, int32_t color) { auto& p = c.picture(n); setArgb(p, x, y, uint32_t(color)), ++p.generation; });
    on(B, u"nativeGetPixels", [](Call& c, int32_t n, Ints to, int32_t at, int32_t stride, int32_t x, int32_t y, int32_t w, int32_t h) {
        const auto& p = c.picture(n);
        for (int32_t j = 0; j < h; ++j) for (int32_t i = 0; i < w; ++i) c.heap().setElement(to.ref, at + j * stride + i, {ValueKind::Word, argbAt(p, x + i, y + j)});
    });
    on(B, u"nativeSetPixels", [](Call& c, int32_t n, Ints from, int32_t at, int32_t stride, int32_t x, int32_t y, int32_t w, int32_t h) {
        auto& p = c.picture(n);
        for (int32_t j = 0; j < h; ++j) { const auto line = c.array<uint32_t>(from, at + j * stride, w); for (int32_t i = 0; i < w; ++i) setArgb(p, x + i, y + j, line[size_t(i)]); }
        ++p.generation;
    });
    on(B, u"nativeSameAs", [](Call& c, int32_t a, int32_t b) { const auto &p = c.picture(a), &q = c.picture(b); return p.config == q.config && p.image->width == q.image->width && p.image->height == q.image->height && p.image->rgba == q.image->rgba; });
    on(B, u"nativeExtractAlpha", [made](Call& c, int32_t n, int32_t paint, Ints offset) {
        const auto* how = paint ? c.state.find<PaintThing>(paint).get() : nullptr;
        int room = 0;
        auto picture = Board::shapeOf(c.picture(n), how ? how->blur.get() : nullptr, room);
        for (int32_t i = 0; offset && i < 2; ++i) c.heap().setElement(offset.ref, i, {ValueKind::Word, uint32_t(-room)});
        return made(c, std::move(picture), true);
    });
    using Out = Ref<u"Ljava/io/OutputStream;">;
    on(B, u"nativeCompress", [](Call& c, int32_t n, int32_t format, int32_t, Out to, Bytes) {   // 0 JPEG, 1 PNG, 2 WebP
        const auto& picture = *c.picture(n).image;
        std::vector<uint8_t> file = format == 0 ? G::encodePlatformJpeg(picture) : std::vector<uint8_t>{};
        if (file.empty() && format != 2) file = G::encodePng(picture);   // a host that writes no JPEG: a PNG, which every reader knows by its first bytes
        if (file.empty()) return false;
        const uint32_t bytes = c.heap().array(u"[B", int32_t(file.size()));
        for (size_t i = 0; i < file.size(); ++i) c.heap().setElement(bytes, int32_t(i), {ValueKind::Word, uint32_t(int32_t(int8_t(file[i])))});
        const auto done = c.machine.send(u"Ljava/io/OutputStream;", u"write", u"([B)V", std::array{Value{ValueKind::Reference, to.ref}, Value{ValueKind::Reference, bytes}});
        if (const auto* raised = std::get_if<JavaException>(&done)) throw *raised;
        return true;
    });

    const auto* F = u"BitmapFactory";
    const auto decode = [made](Call& c, std::span<const uint8_t> file, IRect padding, Options o) -> BitmapRef {
        constexpr const char16_t* kOptions = u"Landroid/graphics/BitmapFactory$Options;";
        const auto option = [&](const char16_t* name) { return o ? int32_t(uint32_t(c.read(kOptions, name, o.ref))) : 0; };
        const auto tell = [&](int32_t w, int32_t h, const char* mime) {
            if (!o) return;
            c.write(kOptions, u"outWidth", o.ref, Java<int32_t>::to(w)), c.write(kOptions, u"outHeight", o.ref, Java<int32_t>::to(h));
            c.write(kOptions, u"outMimeType", o.ref, {ValueKind::Reference, *mime ? c.heap().newString(std::u16string(mime, mime + std::strlen(mime))) : 0});
        };
        Decoded got = decodePicture(file);
        if (!got.image) return tell(-1, -1, ""), BitmapRef{};
        auto& image = *got.image;
        if (const int32_t step = option(u"inSampleSize"); step > 1 && got.chunk.empty()) {
            auto small = std::make_shared<G::Image>();
            small->width = std::max(1, image.width / step), small->height = std::max(1, image.height / step), small->opaque = image.opaque;
            small->rgba.resize(size_t(small->width) * size_t(small->height) * 4);
            for (int y = 0; y < small->height; ++y)
                for (int x = 0; x < small->width; ++x)
                    for (size_t k = 0; k < 4; ++k) {   // the average of what one pixel stands for
                        uint32_t sum = 0, n = 0;
                        for (int j = y * step; j < std::min((y + 1) * step, image.height); ++j) for (int i = x * step; i < std::min((x + 1) * step, image.width); ++i, ++n) sum += image.rgba[(size_t(j) * size_t(image.width) + size_t(i)) * 4 + k];
                        small->rgba[(size_t(y) * size_t(small->width) + size_t(x)) * 4 + k] = uint8_t(n ? sum / n : 0);
                    }
            got.image = std::move(small);
        }
        tell(got.image->width, got.image->height, got.mime);
        if (option(u"inJustDecodeBounds")) return {};
        auto picture = std::make_shared<Picture>();
        picture->image = got.image;
        bool solid = true;
        for (size_t i = 3; solid && i < got.image->rgba.size(); i += 4) solid = got.image->rgba[i] == 255;
        picture->alpha = !solid;
        if (o)
            if (const uint32_t config = uint32_t(c.read(kOptions, u"inPreferredConfig", o.ref)))
                if (const auto want = int32_t(uint32_t(c.read(u"Landroid/graphics/Bitmap$Config;", u"nativeInt", config))); want != 6 && want != 2 && (solid || want == 5)) picture->config = want, coarsen(*picture);
        if (padding) c.set(padding, got.chunk.empty() ? RegionThing::R{-1, -1, -1, -1} : RegionThing::R{got.padding[0], got.padding[1], got.padding[2], got.padding[3]});
        if (o)
            if (const uint32_t bitmap = uint32_t(c.read(kOptions, u"inBitmap", o.ref))) {   // the game gives its own pixels again
                auto& old = c.picture(int32_t(uint32_t(c.read(u"Landroid/graphics/Bitmap;", u"mNativeBitmap", bitmap))));
                if (old.image->width != picture->image->width || old.image->height != picture->image->height) return {};
                old.image->rgba = picture->image->rgba, ++old.generation;
                return {bitmap};
            }
        return made(c, std::move(picture), option(u"inMutable"), got.chunk);
    };
    on(F, u"nativeDecodeByteArray", [decode](Call& c, Bytes data, int32_t from, int32_t n, Options o) { return decode(c, c.array<uint8_t>(data, from, n), {}, o); });
    on(F, u"nativeDecodeStream", [decode](Call& c, Stream in, Bytes, IRect padding, Options o) {
        std::vector<uint8_t> file;
        const uint32_t part = c.heap().array(u"[B", 16384);
        for (;;) {
            const auto got = c.machine.send(u"Ljava/io/InputStream;", u"read", u"([B)I", std::array{Value{ValueKind::Reference, in.ref}, Value{ValueKind::Reference, part}});
            if (const auto* raised = std::get_if<JavaException>(&got)) throw *raised;
            const auto n = int32_t(uint32_t(std::get<Value>(got).bits));
            if (n <= 0 || file.size() > (256u << 20)) break;
            const auto bytes = c.array<uint8_t>(Bytes{part}, 0, n);
            file.insert(file.end(), bytes.begin(), bytes.end());
        }
        return decode(c, file, padding, o);
    });
    on(F, u"nativeDecodeAsset", [decode](Call& c, int32_t asset, IRect padding, Options o) {
        if (!c.state.asset) raise(kArgument, u"no assets");
        return decode(c, c.state.asset(asset), padding, o);
    });
    on(F, u"nativeSetDefaultConfig", [](Call&, int32_t) {});
    on(F, u"nativeIsSeekable", [](Call&, Ref<u"Ljava/io/FileDescriptor;">) { return false; });   // then it is read as a stream
    on(F, u"nativeScaleNinePatch", [](Call& c, Bytes chunk, float scale, IRect padding) {
        const auto bytes = c.array<uint8_t>(chunk);
        auto patch = Patch::read(bytes);
        if (!patch) return chunk;
        const auto to = [&](std::vector<int32_t>& cuts) { int32_t last = -1; for (auto& v : cuts) { v = int32_t(float(v) * scale + .5f); if (v <= last) v = last + 1; last = v; } };
        to(patch->xs), to(patch->ys);
        for (auto& v : patch->padding) v = int32_t(float(v) * scale + .5f);
        if (padding) { const auto r = c.box(padding); c.set(padding, {int32_t(float(r.l) * scale + .5f), int32_t(float(r.t) * scale + .5f), int32_t(float(r.r) * scale + .5f), int32_t(float(r.b) * scale + .5f)}); }
        const auto out = patch->write();
        for (size_t i = 0; i < out.size(); ++i) c.heap().setElement(chunk.ref, int32_t(i), {ValueKind::Word, uint32_t(int32_t(int8_t(out[i])))});
        return chunk;
    });
}

void Drawing::State::rest() {
    const auto gradient = [](ShaderThing::Kind kind, float x0, float y0, float x1, float y1, float radius, std::vector<uint32_t> colors, std::vector<float> places, int tile) {
        auto made = std::make_shared<ShaderThing>();
        made->kind = kind, made->x0 = x0, made->y0 = y0, made->x1 = x1, made->y1 = y1, made->radius = radius, made->places = std::move(places), made->tileX = tile;
        for (const uint32_t c : colors) made->colors.push_back(pxOf(c));
        return made;
    };
    using Many = std::vector<uint32_t>;
    on(u"LinearGradient", u"nativeCreate1", [gradient](Call& c, float x0, float y0, float x1, float y1, Ints colors, Floats places, int32_t tile) { return c.state.add(gradient(ShaderThing::Line, x0, y0, x1, y1, 1, c.array<uint32_t>(colors), places ? c.array<float>(places) : std::vector<float>{}, tile)); });
    on(u"LinearGradient", u"nativeCreate2", [gradient](Call& c, float x0, float y0, float x1, float y1, int32_t a, int32_t b, int32_t tile) { return c.state.add(gradient(ShaderThing::Line, x0, y0, x1, y1, 1, Many{uint32_t(a), uint32_t(b)}, {}, tile)); });
    on(u"RadialGradient", u"nativeCreate1", [gradient](Call& c, float x, float y, float r, Ints colors, Floats places, int32_t tile) { return c.state.add(gradient(ShaderThing::Round, x, y, 0, 0, r, c.array<uint32_t>(colors), places ? c.array<float>(places) : std::vector<float>{}, tile)); });
    on(u"RadialGradient", u"nativeCreate2", [gradient](Call& c, float x, float y, float r, int32_t a, int32_t b, int32_t tile) { return c.state.add(gradient(ShaderThing::Round, x, y, 0, 0, r, Many{uint32_t(a), uint32_t(b)}, {}, tile)); });
    on(u"SweepGradient", u"nativeCreate1", [gradient](Call& c, float x, float y, Ints colors, Floats places) { return c.state.add(gradient(ShaderThing::Sweep, x, y, 0, 0, 1, c.array<uint32_t>(colors), places ? c.array<float>(places) : std::vector<float>{}, 0)); });
    on(u"SweepGradient", u"nativeCreate2", [gradient](Call& c, float x, float y, int32_t a, int32_t b) { return c.state.add(gradient(ShaderThing::Sweep, x, y, 0, 0, 1, Many{uint32_t(a), uint32_t(b)}, {}, 0)); });
    // What a phone's GPU would keep besides: nothing here.
    on(u"LinearGradient", u"nativePostCreate1", [](Call&, int32_t, float, float, float, float, Ints, Floats, int32_t) { return 0; });
    on(u"LinearGradient", u"nativePostCreate2", [](Call&, int32_t, float, float, float, float, int32_t, int32_t, int32_t) { return 0; });
    on(u"RadialGradient", u"nativePostCreate1", [](Call&, int32_t, float, float, float, Ints, Floats, int32_t) { return 0; });
    on(u"RadialGradient", u"nativePostCreate2", [](Call&, int32_t, float, float, float, int32_t, int32_t, int32_t) { return 0; });
    on(u"SweepGradient", u"nativePostCreate1", [](Call&, int32_t, float, float, Ints, Floats) { return 0; });
    on(u"SweepGradient", u"nativePostCreate2", [](Call&, int32_t, float, float, int32_t, int32_t) { return 0; });
    on(u"BitmapShader", u"nativePostCreate", [](Call&, int32_t, int32_t, int32_t, int32_t) { return 0; });
    on(u"ComposeShader", u"nativePostCreate1", [](Call&, int32_t, int32_t, int32_t, int32_t) { return 0; });
    on(u"ComposeShader", u"nativePostCreate2", [](Call&, int32_t, int32_t, int32_t, int32_t) { return 0; });
    on(u"BitmapShader", u"nativeCreate", [](Call& c, int32_t bitmap, int32_t x, int32_t y) { auto made = std::make_shared<ShaderThing>(); made->kind = ShaderThing::Tiles, made->picture = c.state.get<PictureThing>(bitmap).p, made->tileX = x, made->tileY = y; return c.state.add(made); });
    const auto both = [](Call& c, int32_t a, int32_t b, int mode) { auto made = std::make_shared<ShaderThing>(); made->kind = ShaderThing::Both, made->a = c.state.find<ShaderThing>(a), made->b = c.state.find<ShaderThing>(b), made->mode = mode; return c.state.add(made); };
    on(u"ComposeShader", u"nativeCreate1", [both](Call& c, int32_t a, int32_t b, int32_t mode) { const auto how = c.state.find<ModeThing>(mode); return both(c, a, b, how ? how->mode : SrcOver); });
    on(u"ComposeShader", u"nativeCreate2", [both](Call& c, int32_t a, int32_t b, int32_t mode) { return both(c, a, b, mode); });
    on(u"Shader", u"nativeDestructor", [](Call& c, int32_t n, int32_t) { c.state.drop(n); });
    on(u"Shader", u"nativeSetLocalMatrix", [](Call& c, int32_t n, int32_t, int32_t m) { c.state.get<ShaderThing>(n).local = m ? c.state.get<MatThing>(m).m : Mat{}; });

    const auto filter = [](Call& c, int kind, uint32_t color, uint32_t add, int mode) { auto made = std::make_shared<FilterThing>(); made->kind = kind, made->color = color, made->add = add, made->mode = mode; return c.state.add(made); };
    on(u"PorterDuffColorFilter", u"native_CreatePorterDuffFilter", [filter](Call& c, int32_t color, int32_t mode) { return filter(c, 0, uint32_t(color), 0, mode); });
    on(u"PorterDuffColorFilter", u"nCreatePorterDuffFilter", [](Call&, int32_t, int32_t, int32_t) { return 0; });
    on(u"LightingColorFilter", u"native_CreateLightingFilter", [filter](Call& c, int32_t times, int32_t add) { return filter(c, 1, uint32_t(times), uint32_t(add), 0); });
    on(u"LightingColorFilter", u"nCreateLightingFilter", [](Call&, int32_t, int32_t, int32_t) { return 0; });
    on(u"ColorMatrixColorFilter", u"nativeColorMatrixFilter", [](Call& c, Floats a) { auto made = std::make_shared<FilterThing>(); made->kind = 2; const auto all = c.array<float>(a, 0, 20); std::copy(all.begin(), all.end(), made->matrix.begin()); return c.state.add(made); });
    on(u"ColorMatrixColorFilter", u"nColorMatrixFilter", [](Call&, int32_t, Floats) { return 0; });
    on(u"ColorFilter", u"finalizer", [](Call& c, int32_t n, int32_t) { c.state.drop(n); });
    on(u"Xfermode", u"finalizer", [](Call& c, int32_t n) { c.state.drop(n); });
    on(u"PorterDuffXfermode", u"nativeCreateXfermode", [](Call& c, int32_t mode) { auto made = std::make_shared<ModeThing>(); made->mode = mode; return c.state.add(made); });
    on(u"PathEffect", u"nativeDestructor", [](Call& c, int32_t n) { c.state.drop(n); });
    on(u"DashPathEffect", u"nativeCreate", [](Call& c, Floats dash, float phase) { auto made = std::make_shared<EffectThing>(); made->dash = c.array<float>(dash), made->phase = phase; return c.state.add(made); });
    for (const auto& [name, sum] : {std::pair{u"ComposePathEffect", false}, {u"SumPathEffect", true}})
        on(name, u"nativeCreate", [sum = sum](Call& c, int32_t a, int32_t b) { auto made = std::make_shared<EffectThing>(); made->outer = c.state.find<EffectThing>(a), made->inner = c.state.find<EffectThing>(b), made->sum = sum; return c.state.add(made); });
    on(u"MaskFilter", u"nativeDestructor", [](Call& c, int32_t n) { c.state.drop(n); });
    on(u"BlurMaskFilter", u"nativeConstructor", [](Call& c, float radius, int32_t style) { auto made = std::make_shared<BlurThing>(); made->radius = radius, made->style = style; return c.state.add(made); });
    const auto table = [](Call& c, const auto& of) {
        auto made = std::make_shared<BlurThing>();
        for (int i = 0; i < 256; ++i) made->table.push_back(uint8_t(std::clamp(of(i), 0, 255)));
        return c.state.add(made);
    };
    on(u"TableMaskFilter", u"nativeNewTable", [table](Call& c, Bytes values) { const auto all = c.array<uint8_t>(values); return table(c, [&](int i) { return size_t(i) < all.size() ? int(all[size_t(i)]) : 0; }); });
    on(u"TableMaskFilter", u"nativeNewGamma", [table](Call& c, float gamma) { return table(c, [&](int i) { return int(std::pow(float(i) / 255, gamma) * 255 + .5f); }); });
    on(u"TableMaskFilter", u"nativeNewClip", [table](Call& c, int32_t least, int32_t most) {   // all up to `least` is nothing, all from `most` on everything
        least = std::clamp(least, 0, 254), most = std::clamp(most, least + 1, 255);
        return table(c, [&](int i) { return (i - least) * 255 / (most - least); });
    });
    on(u"DrawFilter", u"nativeDestructor", [](Call& c, int32_t n) { c.state.drop(n); });
    on(u"PaintFlagsDrawFilter", u"nativeConstructor", [](Call& c, int32_t clear, int32_t set) { auto made = std::make_shared<FlagsThing>(); made->clear = uint32_t(clear), made->set = uint32_t(set); return c.state.add(made); });

    on(u"Color", u"nativeRGBToHSV", [](Call& c, int32_t r, int32_t g, int32_t b, Floats to) {
        const float red = float(r & 255) / 255, green = float(g & 255) / 255, blue = float(b & 255) / 255, most = std::max({red, green, blue}), span = most - std::min({red, green, blue});
        float hue = span <= 0 ? 0 : most == red ? (green - blue) / span : most == green ? 2 + (blue - red) / span : 4 + (red - green) / span;
        hue = hue < 0 ? hue * 60 + 360 : hue * 60;
        c.set(to, 0, hue), c.set(to, 1, most > 0 ? span / most : 0), c.set(to, 2, most);
    });
    on(u"Color", u"nativeHSVToColor", [](Call& c, int32_t alpha, Floats from) {
        const auto v = c.array<float>(from, 0, 3);
        const float h = v[0] < 0 || v[0] >= 360 ? 0 : v[0] / 60, s = std::clamp(v[1], 0.f, 1.f), top = std::clamp(v[2], 0.f, 1.f), f = h - std::floor(h);
        const float p = top * (1 - s), q = top * (1 - s * f), t = top * (1 - s * (1 - f));
        const float all[6][3] = {{top, t, p}, {q, top, p}, {p, top, t}, {p, q, top}, {t, p, top}, {top, p, q}};
        const auto& rgb = all[size_t(h) % 6];
        return int32_t(uint32_t(alpha & 255) << 24 | uint32_t(byteOf(rgb[0])) << 16 | uint32_t(byteOf(rgb[1])) << 8 | byteOf(rgb[2]));
    });

    const auto* T = u"Typeface";
    on(T, u"nativeCreate", [](Call& c, Text family, int32_t style) { const auto name = c.text(family); return c.state.add(faceNamed(std::string(name.begin(), name.end()), style)); });
    on(T, u"nativeCreateFromTypeface", [](Call& c, int32_t from, int32_t style) {
        const auto old = c.state.find<FaceThing>(from);
        if (!old) return c.state.add(faceNamed("", style));
        static const auto plain = faceNamed("", 0)->font, bold = faceNamed("", 1)->font, italic = faceNamed("", 2)->font;
        const bool own = old->font == plain || old->font == bold || old->font == italic;
        return c.state.add(own ? faceNamed("", style) : faceFrom(old->font, style, int(old->font->traits() & 3)));
    });
    on(T, u"nativeUnref", [](Call& c, int32_t n) { c.state.drop(n); });
    on(T, u"nativeGetStyle", [](Call& c, int32_t n) { return int32_t(c.state.get<FaceThing>(n).style); });
    on(T, u"setGammaForText", [](Call&, float, float) {});   // how dark the edges of letters are on a phone's own screen

    const auto* R = u"Region";
    using Region = Ref<u"Landroid/graphics/Region;">;
    using Rects = std::vector<RegionThing::R>;
    const auto r = [](Call& c, int32_t n) -> RegionThing& { return c.state.get<RegionThing>(n); };
    on(R, u"nativeConstructor", [](Call& c) { return c.state.add(std::make_shared<RegionThing>()); });
    on(R, u"nativeDestructor", [](Call& c, int32_t n) { c.state.drop(n); });
    on(R, u"isEmpty", [](Call& c) { return c.region().rects.empty(); });
    on(R, u"isRect", [](Call& c) { return c.region().rects.size() == 1; });
    on(R, u"isComplex", [](Call& c) { return c.region().rects.size() > 1; });
    on(R, u"contains", [](Call& c, int32_t x, int32_t y) { return c.region().has(x, y); });
    on(R, u"quickContains", [](Call& c, int32_t l, int32_t t, int32_t right, int32_t b) { const auto& all = c.region().rects; return all.size() == 1 && l >= all[0].l && t >= all[0].t && right <= all[0].r && b <= all[0].b; });
    const auto apart = [](const RegionThing::R& a, const RegionThing::R& b) { return a.l >= b.r || b.l >= a.r || a.t >= b.b || b.t >= a.b; };
    on(R, u"quickReject", [apart](Call& c, int32_t l, int32_t t, int32_t right, int32_t b) { return apart(c.region().bounds(), {l, t, right, b}); });
    on(R, u"quickReject", [apart](Call& c, Region o) { return apart(c.region().bounds(), c.region(o.ref).bounds()); });
    on(R, u"translate", [](Call& c, int32_t x, int32_t y, Region to) { Rects all = c.region().rects; for (auto& q : all) q = {q.l + x, q.t + y, q.r + x, q.b + y}; c.region(to ? to.ref : c.self).rects = std::move(all); });
    on(R, u"scale", [](Call& c, float k, Region to) { Rects all = c.region().rects; const auto by = [k](int32_t v) { return int32_t(float(v) * k + .5f); }; for (auto& q : all) q = {by(q.l), by(q.t), by(q.r), by(q.b)}; c.region(to ? to.ref : c.self).rects = std::move(all); });
    on(R, u"nativeEquals", [r](Call& c, int32_t a, int32_t b) { return RegionThing::combined(r(c, a).rects, r(c, b).rects, 3).empty(); });
    on(R, u"nativeSetRegion", [r](Call& c, int32_t n, int32_t o) { const Rects all = r(c, o).rects; r(c, n).rects = all; return !all.empty(); });
    on(R, u"nativeSetRect", [r](Call& c, int32_t n, int32_t l, int32_t t, int32_t right, int32_t b) { auto& all = r(c, n).rects; all.clear(); if (l < right && t < b) all.push_back({l, t, right, b}); return !all.empty(); });
    on(R, u"nativeSetPath", [r](Call& c, int32_t n, int32_t path, int32_t within) {
        const auto& shape = c.state.get<PathThing>(path);
        const Rects clip = r(c, within).rects;
        Rects out;
        const auto limit = r(c, within).bounds();
        const auto b = boxOf(shape.p.bounds());
        const bool inverse = shape.fill & 2;
        const int32_t x0 = inverse ? limit.l : std::max(limit.l, int32_t(std::floor(std::max(b.l, -1e6f)))), y0 = inverse ? limit.t : std::max(limit.t, int32_t(std::floor(std::max(b.t, -1e6f))));
        const int32_t x1 = inverse ? limit.r : std::min(limit.r, int32_t(std::ceil(std::min(b.r, 1e6f)))), y1 = inverse ? limit.b : std::min(limit.b, int32_t(std::ceil(std::min(b.b, 1e6f))));
        if (x0 < x1 && y0 < y1 && int64_t(x1 - x0) * (y1 - y0) < (1 << 26)) {
            std::vector<uint8_t> cover;
            G::rasterize(shape.p, shape.fill & 1, x0, y0, x1, y1, cover);
            for (int32_t y = y0; y < y1; ++y)
                for (int32_t x = x0; x < x1;) {
                    const auto in = [&](int32_t at) { return (cover[size_t(y - y0) * size_t(x1 - x0) + size_t(at - x0)] >= 128) != inverse; };
                    if (!in(x)) { ++x; continue; }
                    const int32_t from = x;
                    while (x < x1 && in(x)) ++x;
                    const auto above = std::find_if(out.rbegin(), out.rend(), [&](const auto& q) { return q.b < y || (q.l == from && q.r == x); });
                    if (above != out.rend() && above->b == y && above->l == from && above->r == x) above->b = y + 1;
                    else out.push_back({from, y, x, y + 1});
                }
        }
        auto& to = r(c, n).rects;
        to = clip.size() == 1 ? std::move(out) : RegionThing::combined(out, clip, 1);
        return !to.empty();
    });
    on(R, u"nativeGetBounds", [r](Call& c, int32_t n, IRect to) { const auto& region = r(c, n); c.set(to, region.bounds()); return !region.rects.empty(); });
    on(R, u"nativeGetBoundaryPath", [r](Call& c, int32_t n, int32_t path) {
        auto& to = c.state.get<PathThing>(path).p;
        to = {};
        for (const auto& q : r(c, n).rects) to.addRect({float(q.l), float(q.t), float(q.r - q.l), float(q.b - q.t)});
        return !to.empty();
    });
    on(R, u"nativeOp", [r](Call& c, int32_t n, int32_t l, int32_t t, int32_t right, int32_t b, int32_t op) { auto& all = r(c, n).rects; all = RegionThing::combined(all, l < right && t < b ? Rects{{l, t, right, b}} : Rects{}, op); return !all.empty(); });
    on(R, u"nativeOp", [r](Call& c, int32_t n, IRect with, int32_t o, int32_t op) { const auto q = c.box(with); auto made = RegionThing::combined(q.l < q.r && q.t < q.b ? Rects{q} : Rects{}, r(c, o).rects, op); auto& all = r(c, n).rects; all = std::move(made); return !all.empty(); });
    on(R, u"nativeOp", [r](Call& c, int32_t n, int32_t a, int32_t b, int32_t op) { auto made = RegionThing::combined(r(c, a).rects, r(c, b).rects, op); auto& all = r(c, n).rects; all = std::move(made); return !all.empty(); });
}

void Drawing::State::more() {
    const auto* K = u"Camera";
    const auto camera = [](Call& c) -> CameraThing& { return c.state.get<CameraThing>(int32_t(uint32_t(c.read(u"Landroid/graphics/Camera;", u"native_instance", c.self)))); };
    on(K, u"nativeConstructor", [](Call& c) { c.write(u"Landroid/graphics/Camera;", u"native_instance", c.self, Java<int32_t>::to(c.state.add(std::make_shared<CameraThing>()))); });
    on(K, u"nativeDestructor", [](Call& c) { c.state.drop(int32_t(uint32_t(c.read(u"Landroid/graphics/Camera;", u"native_instance", c.self)))); });
    on(K, u"save", [camera](Call& c) { auto& k = camera(c); k.saved.push_back(k.now); });
    on(K, u"restore", [camera](Call& c) { auto& k = camera(c); if (!k.saved.empty()) k.now = k.saved.back(), k.saved.pop_back(); });
    on(K, u"translate", [camera](Call& c, float x, float y, float z) { camera(c).add({1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z}); });
    for (const auto& [name, axis] : {std::pair{u"rotateX", 0}, {u"rotateY", 1}, {u"rotateZ", 2}}) on(K, name, [camera, axis = axis](Call& c, float d) { camera(c).turn(axis, d); });
    on(K, u"rotate", [camera](Call& c, float x, float y, float z) { auto& k = camera(c); k.turn(0, x), k.turn(1, y), k.turn(2, z); });
    on(K, u"setLocation", [camera](Call& c, float x, float y, float z) { auto& k = camera(c); k.x = x * 72, k.y = y * 72, k.z = z ? z * 72 : -576; });
    on(K, u"dotWithNormal", [camera](Call& c, float x, float y, float z) { const auto& n = camera(c).now; return x * n[2] + y * n[6] + z * n[10]; });
    on(K, u"nativeGetMatrix", [camera](Call& c, int32_t m) { c.state.get<MatThing>(m).m = camera(c).matrix(); });
    on(K, u"nativeApplyToCanvas", [camera](Call& c, int32_t n) { auto& m = c.state.get<Board>(n).m; m = m * camera(c).matrix(); });

    using Corner = Board::Corner;
    on(u"Canvas", u"nativeDrawVertices", [](Call& c, int32_t n, int32_t mode, int32_t count, Floats at, int32_t atFrom, Floats in, int32_t inFrom, Ints colors, int32_t colorsFrom, Shorts order, int32_t orderFrom, int32_t orderCount, int32_t paint) {
        const auto places = c.array<float>(at, atFrom, count), insides = in ? c.array<float>(in, inFrom, count) : std::vector<float>{};
        const auto hues = colors ? c.array<uint32_t>(colors, colorsFrom, count / 2) : std::vector<uint32_t>{};
        std::vector<uint16_t> which = order ? c.array<uint16_t>(order, orderFrom, orderCount) : std::vector<uint16_t>{};
        if (!order) for (int32_t i = 0; i < count / 2; ++i) which.push_back(uint16_t(i));
        const auto corner = [&](size_t i) {
            const size_t k = which[i];
            if (k * 2 + 1 >= places.size()) raise(kBounds);
            return Corner{{places[k * 2], places[k * 2 + 1]}, in ? G::Point{insides[k * 2], insides[k * 2 + 1]} : G::Point{}, colors ? pxOf(hues[k]) : Px{}};
        };
        auto& board = c.state.get<Board>(n);
        const auto& how = c.state.get<PaintThing>(paint);
        for (size_t i = 0; i + 2 < which.size(); i += mode == 0 ? 3 : 1) board.triangle(corner(mode == 2 ? 0 : i), corner(i + 1), corner(i + 2), how, in.ref, colors.ref);   // triangles, a strip, a fan
    });
    on(u"Canvas", u"nativeDrawBitmapMesh", [](Call& c, int32_t n, int32_t bitmap, int32_t across, int32_t down, Floats at, int32_t from, Ints colors, int32_t colorsFrom, int32_t paint) {
        const int32_t count = (across + 1) * (down + 1);
        const auto places = c.array<float>(at, from, count * 2);
        const auto hues = colors ? c.array<uint32_t>(colors, colorsFrom, count) : std::vector<uint32_t>{};
        PaintThing how = paint ? c.state.get<PaintThing>(paint) : PaintThing{};
        how.shader = std::make_shared<ShaderThing>();
        how.shader->kind = ShaderThing::Tiles, how.shader->picture = c.state.get<PictureThing>(bitmap).p;
        const float w = float(how.shader->picture->image->width) / float(across), h = float(how.shader->picture->image->height) / float(down);
        const auto corner = [&](int32_t x, int32_t y) { const auto k = size_t(y * (across + 1) + x); return Corner{{places[k * 2], places[k * 2 + 1]}, {float(x) * w, float(y) * h}, colors ? pxOf(hues[k]) : Px{}}; };
        auto& board = c.state.get<Board>(n);
        for (int32_t y = 0; y < down; ++y)
            for (int32_t x = 0; x < across; ++x) {
                board.triangle(corner(x, y), corner(x + 1, y), corner(x, y + 1), how, true, colors.ref);
                board.triangle(corner(x + 1, y), corner(x + 1, y + 1), corner(x, y + 1), how, true, colors.ref);
            }
    });

    using Format = Ref<u"Landroid/graphics/PixelFormat;">;
    on(u"PixelFormat", u"nativeClassInit", [](Call&) {});
    on(u"PixelFormat", u"getPixelFormatInfo", [](Call& c, int32_t format, Format to) {
        int32_t bytes = 0, bits = 0;
        switch (format) {
            case 1: case 2: case 5: bytes = 4, bits = 32; break;
            case 3: bytes = 3, bits = 24; break;
            case 4: case 6: case 7: case 10: case 16: case 20: bytes = 2, bits = 16; break;
            case 8: case 9: case 11: bytes = 1, bits = 8; break;
            case 17: bytes = 1, bits = 12; break;
            default: raise(kArgument);
        }
        c.write(u"Landroid/graphics/PixelFormat;", u"bytesPerPixel", to.ref, Java<int32_t>::to(bytes)), c.write(u"Landroid/graphics/PixelFormat;", u"bitsPerPixel", to.ref, Java<int32_t>::to(bits));
    });

    const auto* W = u"RegionIterator";
    on(W, u"nativeConstructor", [](Call& c, int32_t region) { auto made = std::make_shared<RegionWalk>(); for (const auto& q : c.state.get<RegionThing>(region).rects) made->rects.push_back({q.l, q.t, q.r, q.b}); return c.state.add(made); });
    on(W, u"nativeDestructor", [](Call& c, int32_t n) { c.state.drop(n); });
    on(W, u"nativeNext", [](Call& c, int32_t n, IRect to) {
        auto& walk = c.state.get<RegionWalk>(n);
        if (walk.at >= walk.rects.size()) return false;
        const auto& q = walk.rects[walk.at++];
        c.set(to, {q[0], q[1], q[2], q[3]});
        return true;
    });
    on(u"Region", u"nativeToString", [](Call& c, int32_t n) {
        std::string s = "SkRegion(";
        for (const auto& q : c.state.get<RegionThing>(n).rects) s += "(" + std::to_string(q.l) + "," + std::to_string(q.t) + "," + std::to_string(q.r) + "," + std::to_string(q.b) + ")";
        s += ")";
        return Text{c.heap().newString(std::u16string(s.begin(), s.end()))};
    });
}

Drawing::Drawing() : state_(std::make_unique<State>()) {
    state_->matrices(), state_->paths(), state_->paints(), state_->canvases(), state_->bitmaps(*this), state_->rest(), state_->more();
}
Drawing::~Drawing() = default;
bool Drawing::has(std::u16string_view owner, std::u16string_view name, std::u16string_view signature) const { return state_->natives.contains(State::View{owner, name, signature}); }
int32_t Drawing::typeface(std::vector<uint8_t> file) {
    auto font = G::TrueTypeFont::load(std::move(file));
    return font ? state_->add(faceFrom(std::move(font), 0, 0)) : 0;
}

std::optional<Value> Drawing::invoke(Machine& machine, std::u16string_view owner, std::u16string_view name, std::u16string_view signature,
                                     bool isStatic, std::span<const Value> args) {
    if (!owner.starts_with(u"Landroid/graphics/")) return std::nullopt;
    const auto found = state_->natives.find(State::View{owner, name, signature});
    if (found == state_->natives.end()) return std::nullopt;
    State::Call call{*state_, machine, isStatic || args.empty() ? 0 : uint32_t(args.front().bits)};
    return found->second(call, isStatic ? args : args.subspan(1));
}
std::shared_ptr<Picture> Drawing::pictureOf(Machine& machine, uint32_t bitmap) {
    if (!bitmap || machine.heap().typeOf(bitmap) != u"Landroid/graphics/Bitmap;") return nullptr;
    const State::Call call{*state_, machine, 0};
    return pictureOf(int32_t(uint32_t(call.read(u"Landroid/graphics/Bitmap;", u"mNativeBitmap", bitmap))));
}
void Drawing::setAssets(std::function<std::vector<uint8_t>(int32_t)> read) { state_->asset = std::move(read); }
std::shared_ptr<Picture> Drawing::pictureOf(int32_t handle) {
    const auto thing = state_->find<PictureThing>(handle);
    return thing ? thing->p : nullptr;
}
uint32_t Drawing::newBitmap(Machine& machine, std::shared_ptr<Picture> picture, bool isMutable, int32_t density, std::span<const uint8_t> chunk) {
    auto thing = std::make_shared<PictureThing>();
    thing->p = std::move(picture);
    uint32_t bytes = 0;
    if (!chunk.empty()) {
        bytes = machine.heap().array(u"[B", int32_t(chunk.size()));
        for (size_t i = 0; i < chunk.size(); ++i) machine.heap().setElement(bytes, int32_t(i), {ValueKind::Word, uint32_t(int32_t(int8_t(chunk[i])))});
    }
    const auto made = machine.instantiate(u"Landroid/graphics/Bitmap;", u"(I[BZ[BI)V",
        std::array{Java<int32_t>::to(state_->add(std::move(thing))), Value{ValueKind::Reference, 0}, Java<bool>::to(isMutable), Value{ValueKind::Reference, bytes}, Java<int32_t>::to(density)});
    if (const auto* raised = std::get_if<JavaException>(&made)) throw *raised;
    return uint32_t(std::get<Value>(made).bits);
}

std::vector<uint8_t> robotoFile(int which) {
    return which == 1 ? unpacked(kRobotoBold, kRobotoBoldSize) : which == 2 ? unpacked(kRobotoItalic, kRobotoItalicSize) : unpacked(kRobotoRegular, kRobotoRegularSize);
}

} // namespace Hydrogen::Runtime::Android::Dex
