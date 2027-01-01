// HydrogenVM — effects over the finished picture (see ScreenEffect.hpp). The same maths twice, as in Finish.cpp: on the
// processor for games that UIKit draws and to check the other one, which is a shader.
#include "runtime/gl/ScreenEffect.hpp"
#include "runtime/Process.hpp"
#include "runtime/gl/HostGLInternal.hpp"
#include "runtime/graphics/Graphics.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <vector>

namespace Hydrogen::Runtime {

namespace {

constexpr std::array<const char*, size_t(ScreenEffect::kCount)> kNames = {"", "pixels", "film", "negative", "rainbow", "waves", "bubble", "mirror", "heat", "pocket", "dream"};

int64_t nowNs() { return std::chrono::steady_clock::now().time_since_epoch().count(); }

// Where a pixel's colour comes from, both 0...1. `side`: the shorter side in pixels, divided into 48 giant ones.
void from(ScreenEffect e, float& x, float& y, float width, float height, float t) {
    const float block = std::max(1.f, std::min(width, height) / (e == ScreenEffect::Pocket ? 144.f : 48.f));
    switch (e) {
        case ScreenEffect::GiantPixels: case ScreenEffect::Pocket:
            x = (std::floor(x * width / block) + 0.5f) * block / width;
            y = (std::floor(y * height / block) + 0.5f) * block / height;
            break;
        case ScreenEffect::Waves:
            x += std::sin(y * 18.f + t * 3.f) * 0.012f;
            y += std::sin(x * 15.f + t * 2.3f) * 0.012f;
            break;
        case ScreenEffect::Bubble: {
            const float dx = x - 0.5f, dy = y - 0.5f, way = 0.55f + 0.9f * (dx * dx + dy * dy);
            x = 0.5f + dx * way; y = 0.5f + dy * way;
            break;
        }
        case ScreenEffect::Mirror: x = x < 0.5f ? x : 1.f - x; break;
        default: break;
    }
}

const char* kVertex = "attribute vec2 corner;\nvarying vec2 at;\nvoid main() { at = corner * 0.5 + 0.5; gl_Position = vec4(corner, 0.0, 1.0); }\n";

std::string fragmentFor(ScreenEffect e) {
    std::string s = "#ifdef GL_ES\n#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n#endif\n"
                    "varying vec2 at;\nuniform sampler2D game;\nuniform vec2 size;\nuniform float t;\n"
                    "float grey(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\nvoid main() {\n  vec2 p = at;\n";
    switch (e) {
        case ScreenEffect::GiantPixels: s += "  vec2 b = max(1.0, min(size.x, size.y) / 48.0) / size;\n  p = (floor(p / b) + 0.5) * b;\n"; break;
        case ScreenEffect::Pocket: s += "  vec2 b = max(1.0, min(size.x, size.y) / 144.0) / size;\n  p = (floor(p / b) + 0.5) * b;\n"; break;
        case ScreenEffect::Waves: s += "  p.x += sin(p.y * 18.0 + t * 3.0) * 0.012;\n  p.y += sin(p.x * 15.0 + t * 2.3) * 0.012;\n"; break;
        case ScreenEffect::Bubble: s += "  vec2 d = p - 0.5;\n  p = 0.5 + d * (0.55 + 0.9 * dot(d, d));\n"; break;
        case ScreenEffect::Mirror: s += "  p.x = p.x < 0.5 ? p.x : 1.0 - p.x;\n"; break;
        default: break;
    }
    s += "  vec4 c = texture2D(game, clamp(p, 0.0, 1.0));\n";
    switch (e) {
        case ScreenEffect::OldFilm:
            s += "  float g = grey(c.rgb) * (0.92 + 0.08 * sin(t * 23.0)) * (1.0 - 0.9 * dot(at - 0.5, at - 0.5));\n  c.rgb = min(g * vec3(1.07, 0.95, 0.74), vec3(c.a));\n"; break;
        case ScreenEffect::Negative: s += "  c.rgb = vec3(c.a) - c.rgb;\n"; break;
        case ScreenEffect::Rainbow:
            s += "  float a = t * 1.6;\n  float k = cos(a);\n  float n = sin(a) * 0.57735;\n  float m = (1.0 - k) / 3.0;\n"
                 "  c.rgb = clamp(vec3(dot(c.rgb, vec3(k + m, m - n, m + n)), dot(c.rgb, vec3(m + n, k + m, m - n)), dot(c.rgb, vec3(m - n, m + n, k + m))), 0.0, c.a);\n"; break;
        case ScreenEffect::Heat:
            s += "  float g = c.a > 0.0 ? grey(c.rgb) / c.a : 0.0;\n  c.rgb = clamp(vec3(g * 3.0 - 1.0, 1.5 - abs(g * 3.0 - 1.9), 1.2 - abs(g * 3.0 - 0.8)), 0.0, 1.0) * c.a;\n"; break;
        case ScreenEffect::Pocket:
            s += "  float g = c.a > 0.0 ? min(3.0, floor(grey(c.rgb) / c.a * 4.0)) / 3.0 : 0.0;\n  c.rgb = mix(vec3(0.06, 0.22, 0.06), vec3(0.61, 0.74, 0.06), g) * c.a;\n"; break;
        case ScreenEffect::Dream:
            s += "  vec2 o = vec2(min(size.x, size.y) / 90.0) / size;\n  vec4 b = texture2D(game, p + o) + texture2D(game, p - o) + texture2D(game, p + vec2(o.x, -o.y)) + texture2D(game, p + vec2(-o.x, o.y));\n"
                 "  c = min(c * 0.4 + b * 0.2, vec4(1.0));\n  c.rgb = min(c.rgb, vec3(c.a));\n"; break;
        default: break;
    }
    return s + "  gl_FragColor = c;\n}\n";
}

} // namespace

ScreenEffect screenEffectNamed(const std::string& name) {
    for (size_t i = 1; i < kNames.size(); ++i) if (name == kNames[i]) return ScreenEffect(i);
    return ScreenEffect::None;
}

void applyScreenEffect(uint8_t* rgba, int width, int height, ScreenEffect e, float t) {
    if (e == ScreenEffect::None || width <= 0 || height <= 0) return;
    const float w = float(width), h = float(height);
    const std::vector<uint8_t> game(rgba, rgba + size_t(width) * size_t(height) * 4);
    const auto texel = [&](float x, float y, float* c) {
        const int xx = std::clamp(int(x * w), 0, width - 1), yy = std::clamp(int(y * h), 0, height - 1);
        const uint8_t* p = &game[(size_t(yy) * size_t(width) + size_t(xx)) * 4];
        for (int i = 0; i < 4; ++i) c[i] = float(p[i]) / 255.f;
    };
    const bool moves = e == ScreenEffect::GiantPixels || e == ScreenEffect::Pocket || e == ScreenEffect::Waves || e == ScreenEffect::Bubble || e == ScreenEffect::Mirror;
    const float a = t * 1.6f, k = std::cos(a), n = std::sin(a) * 0.57735f, m = (1 - k) / 3;
    const float flicker = 0.92f + 0.08f * std::sin(t * 23.f), ox = std::min(w, h) / 90.f / w, oy = std::min(w, h) / 90.f / h;
    for (int yy = 0; yy < height; ++yy) for (int xx = 0; xx < width; ++xx) {
        const float atX = (float(xx) + 0.5f) / w, atY = (float(yy) + 0.5f) / h;
        float x = atX, y = atY, c[4];
        if (moves) from(e, x, y, w, h, t);
        texel(x, y, c);
        const float grey = c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f, own = c[3] > 0 ? grey / c[3] : 0;
        switch (e) {
            case ScreenEffect::OldFilm: {
                const float g = grey * flicker * (1 - 0.9f * ((atX - 0.5f) * (atX - 0.5f) + (atY - 0.5f) * (atY - 0.5f)));
                c[0] = std::min(g * 1.07f, c[3]); c[1] = std::min(g * 0.95f, c[3]); c[2] = std::min(g * 0.74f, c[3]);
                break;
            }
            case ScreenEffect::Negative: for (int i = 0; i < 3; ++i) c[i] = c[3] - c[i]; break;
            case ScreenEffect::Rainbow: {
                const float r = c[0], g = c[1], b = c[2];
                c[0] = std::clamp(r * (k + m) + g * (m - n) + b * (m + n), 0.f, c[3]);
                c[1] = std::clamp(r * (m + n) + g * (k + m) + b * (m - n), 0.f, c[3]);
                c[2] = std::clamp(r * (m - n) + g * (m + n) + b * (k + m), 0.f, c[3]);
                break;
            }
            case ScreenEffect::Heat:
                c[0] = std::clamp(own * 3 - 1, 0.f, 1.f) * c[3];
                c[1] = std::clamp(1.5f - std::abs(own * 3 - 1.9f), 0.f, 1.f) * c[3];
                c[2] = std::clamp(1.2f - std::abs(own * 3 - 0.8f), 0.f, 1.f) * c[3];
                break;
            case ScreenEffect::Pocket: {
                const float g = std::min(3.f, std::floor(own * 4)) / 3;
                c[0] = (0.06f + 0.55f * g) * c[3]; c[1] = (0.22f + 0.52f * g) * c[3]; c[2] = 0.06f * c[3];
                break;
            }
            case ScreenEffect::Dream: {
                float sum[4] = {};
                for (const auto [sx, sy] : {std::pair(1.f, 1.f), {-1.f, -1.f}, {1.f, -1.f}, {-1.f, 1.f}}) {
                    float o[4];
                    texel(x + sx * ox, y + sy * oy, o);
                    for (int i = 0; i < 4; ++i) sum[i] += o[i];
                }
                for (int i = 0; i < 4; ++i) c[i] = std::min(1.f, c[i] * 0.4f + sum[i] * 0.2f);
                for (int i = 0; i < 3; ++i) c[i] = std::min(c[i], c[3]);
                break;
            }
            default: break;
        }
        uint8_t* out = rgba + (size_t(yy) * size_t(width) + size_t(xx)) * 4;
        for (int i = 0; i < 4; ++i) out[i] = uint8_t(std::clamp(c[i], 0.f, 1.f) * 255.f + 0.5f);
    }
}

// ------------------------------------------------------------------ on the graphics chip ---

struct ScreenEffects::Studio {
    std::unique_ptr<HostGL::HostContext> own;
    uint32_t group = 0;
    std::array<uint32_t, size_t(ScreenEffect::kCount)> program{};
    uint32_t readFbo = 0, texture = 0;
    int width = 0, height = 0;
    uint32_t coverProgram = 0, coverTexture = 0;
    std::shared_ptr<const Graphics::Image> cover;   // what coverTexture holds
    bool failed = false;
};

namespace {
uint32_t programOf(const HostGL::Fns& gl, const char* vertex, const char* fragment) {   // 0: it can't be made here
    const char* sources[] = {vertex, fragment};
    const uint32_t program = gl.glCreateProgram();
    for (int i = 0; i < 2; ++i) {
        const uint32_t shader = gl.glCreateShader(i ? 0x8B30 : 0x8B31);
        gl.glShaderSource(shader, 1, &sources[i], nullptr);
        gl.glCompileShader(shader);
        gl.glAttachShader(program, shader);
    }
    gl.glBindAttribLocation(program, 0, "corner");
    gl.glLinkProgram(program);
    int32_t linked = 0;
    gl.glGetProgramiv(program, 0x8B82, &linked);
    return linked ? program : 0;
}
void fillScreen(const HostGL::Fns& gl) {
    static const float kCorners[] = {-1, -1, 3, -1, -1, 3};
    gl.glVertexAttribPointer(0, 2, 0x1406, 0, 0, kCorners);
    gl.glEnableVertexAttribArray(0);
    gl.glDrawArrays(4, 0, 3);
}
}

ScreenEffects::ScreenEffects(Process& p) : p_(p) {}
ScreenEffects::~ScreenEffects() = default;   // HostGL closes the contexts of a game that ends (forget)

void ScreenEffects::set(ScreenEffect effect) {
    if (effect_.exchange(effect) != effect) since_ = nowNs();
}
float ScreenEffects::seconds() const { return float(double(nowNs() - since_.load()) / 1e9); }

void ScreenEffects::cover(std::shared_ptr<const Graphics::Image> picture) {
    std::lock_guard lk(studioMu_);
    cover_ = std::move(picture), covered_ = cover_ != nullptr;
}

void ScreenEffects::forget(uint32_t group) {
    std::lock_guard lk(studioMu_);
    if (!studio_ || (group && studio_->group != group)) return;
    if (studio_->own) HostGL::closeOwnContext(p_, *studio_->own);
    studio_.reset();
}

const uint8_t* ScreenEffects::over(const uint8_t* rgba, int width, int height) {
    const ScreenEffect effect = now();
    if (effect == ScreenEffect::None || !rgba || width <= 0 || height <= 0 || nowNs() - onChip_.load() < 2'000'000'000) return rgba;
    copy_.assign(rgba, rgba + size_t(width) * size_t(height) * 4);
    applyScreenEffect(copy_.data(), width, height, effect, seconds());
    return copy_.data();
}

void ScreenEffects::draw(HostGL::HostContext* hc, uint32_t drawn, int width, int height) {
    const ScreenEffect effect = now();
    if ((effect == ScreenEffect::None && !covered_) || width <= 0 || height <= 0) return;
    std::lock_guard lk(studioMu_);
    if (!studio_ || studio_->group != hc->guestSharegroup) {
        if (studio_ && studio_->own) HostGL::closeOwnContext(p_, *studio_->own);
        studio_ = std::make_unique<Studio>();
        studio_->group = hc->guestSharegroup;
        studio_->own = HostGL::openOwnContext(p_, hc->guestSharegroup);
        studio_->failed = !studio_->own || !studio_->own->fn.glCreateProgram || !studio_->own->fn.glFramebufferRenderbuffer;
        if (studio_->failed) p_.logf(LogLevel::Info, "Effects: nothing can be drawn over this game's pictures here");
    }
    Studio& s = *studio_;
    if (s.failed) return;
    if (hc->fn.glFlush) hc->fn.glFlush();
    HostGL::useOwnContext(p_, *s.own, [&] {
        const auto& gl = s.own->fn;
        if (!s.readFbo) gl.glGenFramebuffers(1, &s.readFbo);
        gl.glBindFramebuffer(0x8D40, s.readFbo);
        gl.glFramebufferRenderbuffer(0x8D40, 0x8CE0, 0x8D41, drawn);
        if (gl.glCheckFramebufferStatus(0x8D40) != 0x8CD5) return;
        gl.glViewport(0, 0, width, height);
        const int32_t smooth = 0x2601, edge = 0x812F;
        if (cover_) {
            if (!s.coverProgram) {
                s.coverProgram = programOf(gl, "attribute vec2 corner;\nvarying vec2 at;\nvoid main() { at = vec2(corner.x * 0.5 + 0.5, 0.5 - corner.y * 0.5); gl_Position = vec4(corner, 0.0, 1.0); }\n",
                                           "#ifdef GL_ES\nprecision mediump float;\n#endif\nvarying vec2 at;\nuniform sampler2D views;\nvoid main() { gl_FragColor = texture2D(views, at); }\n");
                if (!s.coverProgram) { s.failed = true; return; }
            }
            if (!s.coverTexture) gl.glGenTextures(1, &s.coverTexture);
            gl.glBindTexture(0x0DE1, s.coverTexture);
            if (s.cover != cover_) {
                for (const uint32_t name : {0x2800u, 0x2801u}) gl.glTexParameteri(0x0DE1, name, smooth);
                for (const uint32_t name : {0x2802u, 0x2803u}) gl.glTexParameteri(0x0DE1, name, edge);
                gl.glTexImage2D(0x0DE1, 0, 0x1908, cover_->width, cover_->height, 0, 0x1908, 0x1401, cover_->rgba.data());
                s.cover = cover_;
            }
            gl.glEnable(0x0BE2);
            gl.glBlendFunc(1, 0x0303);   // over what is there: the picture is premultiplied
            gl.glUseProgram(s.coverProgram);
            fillScreen(gl);
        }
        gl.glDisable(0x0BE2);
        if (effect == ScreenEffect::None) {
            gl.glFramebufferRenderbuffer(0x8D40, 0x8CE0, 0x8D41, 0);
            gl.glFlush();
            return;
        }
        uint32_t& program = s.program[size_t(effect)];
        if (!program) {
            program = programOf(gl, kVertex, fragmentFor(effect).c_str());
            if (!program) { s.failed = true; return; }
        }
        if (!s.texture) gl.glGenTextures(1, &s.texture);
        gl.glBindTexture(0x0DE1, s.texture);
        if (s.width != width || s.height != height) {
            for (const uint32_t name : {0x2800u, 0x2801u}) gl.glTexParameteri(0x0DE1, name, smooth);
            for (const uint32_t name : {0x2802u, 0x2803u}) gl.glTexParameteri(0x0DE1, name, edge);
            gl.glTexImage2D(0x0DE1, 0, 0x1908, width, height, 0, 0x1908, 0x1401, nullptr);
            s.width = width; s.height = height;
        }
        gl.glCopyTexSubImage2D(0x0DE1, 0, 0, 0, 0, 0, width, height);
        gl.glUseProgram(program);
        gl.glUniform2f(gl.glGetUniformLocation(program, "size"), float(width), float(height));
        gl.glUniform1f(gl.glGetUniformLocation(program, "t"), seconds());
        fillScreen(gl);
        gl.glFramebufferRenderbuffer(0x8D40, 0x8CE0, 0x8D41, 0);
        gl.glFlush();
        onChip_ = nowNs();
    });
}

} // namespace Hydrogen::Runtime
