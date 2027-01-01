// HydrogenVM — Corruption Mode, on the way to the graphics chip (see Glitch.hpp).
#include "runtime/gl/Glitch.hpp"
#include "runtime/Heap.hpp"
#include "runtime/Process.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace Hydrogen::Runtime {

using HostGL::HostContext;
using HostGL::hgGetInt;
using Kind = Corruptor::Kind;

namespace {

constexpr uint32_t kTexture2D = 0x0DE1, kArrayBuffer = 0x8892, kElementBuffer = 0x8893, kByte = 0x1400, kUByte = 0x1401, kShort = 0x1402,
                   kUShort = 0x1403, kUInt = 0x1405, kFloat = 0x1406, kFixed = 0x140C, kRgba = 0x1908, kFramebuffer = 0x8D40;
constexpr size_t kMostKept = 96u << 20;
constexpr int kLargestGarbage = 1024;

size_t sizeOf(uint32_t type) {
    return type == kFloat || type == kFixed || type == kUInt ? 4 : type == kShort || type == kUShort ? 2 : type == kByte || type == kUByte ? 1 : 0;
}
float unit(uint32_t h) { return float(h & 0xFFFFFF) / float(0x1000000); }
float between(uint32_t h, float low, float high) { return low + (high - low) * unit(h); }

float get(const uint8_t* p, uint32_t type) {
    switch (type) {
        case kFloat: { float f; std::memcpy(&f, p, 4); return f; }
        case kFixed: { int32_t i; std::memcpy(&i, p, 4); return float(i) / 65536.0f; }
        case kShort: { int16_t i; std::memcpy(&i, p, 2); return float(i); }
        case kUShort: { uint16_t i; std::memcpy(&i, p, 2); return float(i); }
        case kByte: return float(int8_t(*p));
        default: return float(*p);
    }
}
void set(uint8_t* p, uint32_t type, float f) {
    const auto whole = [&](auto like) {
        using T = decltype(like);
        const T i = T(std::clamp(f, float(std::numeric_limits<T>::min()), float(std::numeric_limits<T>::max())));
        std::memcpy(p, &i, sizeof i);
    };
    switch (type) {
        case kFloat: std::memcpy(p, &f, 4); break;
        case kFixed: { const int32_t i = int32_t(std::clamp(f, -32000.0f, 32000.0f) * 65536.0f); std::memcpy(p, &i, 4); break; }
        case kShort: whole(int16_t{}); break;
        case kUShort: whole(uint16_t{}); break;
        case kByte: whole(int8_t{}); break;
        default: whole(uint8_t{});
    }
}
bool isUsable(float f) { return std::isfinite(f) && std::fabs(f) < 1e6f; }

} // namespace

// ------------------------------------------------------------------ what the game does ---

void Glitcher::activeTexture(HostContext* hc, uint32_t unit) {
    std::lock_guard lk(mu_);
    held_[hc].active = unit - 0x84C0;
}
void Glitcher::bindsTexture(HostContext* hc, uint32_t name) {
    std::lock_guard lk(mu_);
    Held& h = held_[hc];
    if (h.active < 8) h.unit[h.active] = name;
}
void Glitcher::uploadsTexture(HostContext* hc, uint32_t name, int width, int height, bool filled) {
    std::lock_guard lk(mu_);
    Texture& t = groups_[hc->guestSharegroup].textures[name];
    t.width = width; t.height = height;
    t.filled |= filled;
    changesTexture(hc, name);
}
void Glitcher::changesTexture(HostContext* hc, uint32_t name) {
    std::lock_guard lk(mu_);
    auto& all = groups_[hc->guestSharegroup].textures;
    const auto it = all.find(name);
    if (it == all.end()) return;
    it->second.changes = std::min(it->second.changes + 1, 1000);
    it->second.version = 0;   // its garbage is made anew, out of what it shows now
}
void Glitcher::deletesTexture(HostContext* hc, uint32_t name) {
    std::lock_guard lk(mu_);
    auto& all = groups_[hc->guestSharegroup].textures;
    const auto it = all.find(name);
    if (it == all.end()) return;
    if (it->second.garbage) hc->fn.glDeleteTextures(1, &it->second.garbage);
    all.erase(it);
    for (uint32_t& u : held_[hc].unit) if (u == name) u = 0;
}
void Glitcher::fillsBuffer(HostContext* hc, uint32_t target, size_t size, const void* data) {
    const uint32_t name = target == kArrayBuffer ? uint32_t(hgGetInt(hc, 0x8894)) : target == kElementBuffer ? uint32_t(hgGetInt(hc, 0x8895)) : 0;
    if (!name) return;
    std::lock_guard lk(mu_);
    Buffer& b = groups_[hc->guestSharegroup].buffers[name];
    kept_ -= b.was.size();
    b.done.clear();
    if (kept_ + size > kMostKept) { b.was = {}; return; }
    if (data) b.was.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    else b.was.assign(size, 0);
    kept_ += size;
}
void Glitcher::fillsPart(HostContext* hc, uint32_t target, size_t offset, size_t size, const void* data) {
    const uint32_t name = target == kArrayBuffer ? uint32_t(hgGetInt(hc, 0x8894)) : target == kElementBuffer ? uint32_t(hgGetInt(hc, 0x8895)) : 0;
    if (!name || !data) return;
    std::lock_guard lk(mu_);
    auto& all = groups_[hc->guestSharegroup].buffers;
    const auto it = all.find(name);
    if (it == all.end() || offset > it->second.was.size() || size > it->second.was.size() - offset) return;
    std::memcpy(it->second.was.data() + offset, data, size);
    it->second.done.clear();   // the next draw breaks it anew, all of it
}
void Glitcher::deletesBuffer(HostContext* hc, uint32_t name) {
    std::lock_guard lk(mu_);
    auto& all = groups_[hc->guestSharegroup].buffers;
    if (const auto it = all.find(name); it != all.end()) { kept_ -= it->second.was.size(); all.erase(it); }
}
void Glitcher::points(HostContext* hc, bool toPicture, int size, uint32_t type, int stride, const void* data) {
    const uint32_t buffer = uint32_t(hgGetInt(hc, 0x8894));
    std::lock_guard lk(mu_);
    Held& h = held_[hc];
    (toPicture ? h.picture : h.corners) = {size, type, stride, static_cast<const uint8_t*>(data), buffer, -1, false, true};
}
uint32_t Glitcher::key(HostContext* hc) {
    std::lock_guard lk(mu_);
    return held_[hc].unit[0];
}

// ------------------------------------------------------------------ corners ---

// One by one, always the same for the same model. `data` holds as many corners as fit, `stride` apart.
bool Glitcher::change(uint8_t* data, size_t bytes, size_t stride, int size, uint32_t type, Kind kind, const Corruptor::Glitches& all, uint32_t key) const {
    const size_t part = sizeOf(type), one = part * size_t(size);
    if (!part || !stride || bytes < one) return false;
    const size_t n = (bytes - one) / stride + 1;
    const int axes = std::min(size, kind == Kind::Skin ? 2 : 3);
    const auto at = [&](size_t i, int axis) { return data + i * stride + size_t(axis) * part; };
    float low[3], high[3], reach[3];
    bool any = false;
    for (int a = 0; a < axes; ++a) {
        low[a] = std::numeric_limits<float>::max(); high[a] = -low[a];
        for (size_t i = 0; i < n; ++i) if (const float f = get(at(i, a), type); isUsable(f)) { low[a] = std::min(low[a], f); high[a] = std::max(high[a], f); }
        reach[a] = high[a] >= low[a] ? high[a] - low[a] : 0;
        any |= reach[a] > 0;
    }
    if (!any) return false;
    // A plain sheet over all of the screen: the game's own effects. Broken, nothing of the rest could be seen.
    if (kind == Kind::Model && n <= 6 && axes >= 2 && std::fabs(low[0] + 1) < 0.01f && std::fabs(high[0] - 1) < 0.01f && std::fabs(low[1] + 1) < 0.01f && std::fabs(high[1] - 1) < 0.01f)
        return false;
    // Flat things have no thickness, but what flies off them does.
    const float widest = *std::max_element(reach, reach + axes);
    const int strength = p_.corruptor().strength();
    const float much = float(strength);
    bool changed = false;
    int left = strength + 1;   // as many on one model; with more of them only a cloud of triangles is left
    const auto put = [&](size_t i, int axis, float f) { if (isUsable(get(at(i, axis), type)) && isUsable(f)) { set(at(i, axis), type, f); changed = true; } };
    for (const Corruptor::Glitch& g : *all) {
        if (g.kind != kind) continue;
        const uint32_t h = Corruptor::mix(g.seed, key);
        if (h % 100 >= uint32_t(25 + 20 * strength)) continue;   // not every model
        if (left-- <= 0) break;
        const int axis = int(h >> 8) % axes;
        if (kind == Kind::Skin) {   // the picture slips on the model
            const size_t piece = 3 + (h >> 10) % 60;
            for (size_t i = 0; i < n; ++i) {
                const uint32_t v = Corruptor::mix(h, uint32_t(i / piece));
                if (v % 100 < uint32_t(12 * strength)) put(i, axis, get(at(i, axis), type) + between(v >> 8, -0.3f, 0.3f) * reach[axis] * much);
            }
            continue;
        }
        switch (h >> 12 & 3) {
            case 0:   // single corners fly far away: the spikes
                for (size_t i = 0; i < n; ++i) {
                    const uint32_t v = Corruptor::mix(h, uint32_t(i));
                    if (v % 400 >= uint32_t(3 * strength)) continue;
                    for (int a = 0; a < axes; ++a) put(i, a, get(at(i, a), type) + between(Corruptor::mix(v, uint32_t(a)), -0.8f, 0.8f) * widest * much);
                }
                break;
            case 1:   // corners that take the place of another one
                for (size_t i = 0; i < n; ++i) {
                    const uint32_t v = Corruptor::mix(h, uint32_t(i));
                    if (v % 200 >= uint32_t(4 * strength)) continue;
                    const size_t other = (i + 1 + (v >> 8) % 64) % n;
                    for (int a = 0; a < axes; ++a) put(i, a, get(at(other, a), type));
                }
                break;
            case 2: {   // whole pieces are pulled out of it
                const size_t piece = 12 + (h >> 16) % 50;
                for (size_t i = 0; i < n; ++i) {
                    const uint32_t v = Corruptor::mix(h, uint32_t(i / piece));
                    if (v % 100 < uint32_t(5 * strength)) put(i, axis, get(at(i, axis), type) + between(v >> 8, -0.4f, 0.4f) * widest * much);
                }
                break;
            }
            default: {   // everything on a coarse grid
                const float step = widest / between(h >> 16, 40.0f, 90.0f) * much;
                for (size_t i = 0; i < n; ++i) for (int a = 0; a < axes; ++a) put(i, a, std::round(get(at(i, a), type) / step) * step);
            }
        }
    }
    return changed;
}

Glitcher::Layout Glitcher::attribute(HostContext* hc, int location) {
    Layout l;
    if (location < 0 || !hc->fn.glGetVertexAttribiv || !hc->fn.glGetVertexAttribPointerv) return l;
    const auto ask = [&](uint32_t what) { int32_t v[4] = {}; hc->fn.glGetVertexAttribiv(uint32_t(location), what, v); return v[0]; };
    l.on = ask(0x8622) != 0;
    if (!l.on) return l;
    l.size = ask(0x8623); l.stride = ask(0x8624); l.type = uint32_t(ask(0x8625)); l.normalized = ask(0x886A) != 0; l.buffer = uint32_t(ask(0x889F));
    void* data = nullptr;
    hc->fn.glGetVertexAttribPointerv(uint32_t(location), 0x8645, &data);
    l.data = static_cast<const uint8_t*>(data);
    l.location = location;
    return l;
}

// Which of a program's inputs are the corners, and which say where on the picture they lie. Games name them so.
std::pair<int, int> Glitcher::namesOf(HostContext* hc, Held& held, uint32_t program) {
    if (const auto it = held.programs.find(program); it != held.programs.end()) return it->second;
    std::pair<int, int> found{-1, -1};
    int32_t n = 0;
    hc->fn.glGetProgramiv(program, 0x8B89, &n);   // ACTIVE_ATTRIBUTES
    int lowest = 99;
    for (int32_t i = 0; i < n; ++i) {
        char name[128] = {};
        int32_t length = 0, size = 0;
        uint32_t type = 0;
        hc->fn.glGetActiveAttrib(program, uint32_t(i), int32_t(sizeof name) - 1, &length, &size, &type, name);
        const int at = hc->fn.glGetAttribLocation(program, name);
        if (at < 0) continue;
        std::string text = name;
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        const auto has = [&](const char* w) { return text.find(w) != std::string::npos; };
        if (has("tex") || has("uv")) { if (found.second < 0) found.second = at; }
        else if (has("pos") || has("vert") || has("vtx")) { if (found.first < 0) found.first = at; }
        lowest = std::min(lowest, at);
    }
    if (found.first < 0 && lowest != 99 && lowest != found.second) found.first = lowest;
    return held.programs[program] = found;
}

void Glitcher::putBack(HostContext* hc, Group& g) {
    const uint32_t bound = uint32_t(hgGetInt(hc, 0x8894));
    for (auto& [name, b] : g.buffers) {
        if (b.done.empty()) continue;
        hc->fn.glBindBuffer(kArrayBuffer, name);
        hc->fn.glBufferSubData(kArrayBuffer, 0, intptr_t(b.was.size()), b.was.data());
        b.done.clear();
    }
    hc->fn.glBindBuffer(kArrayBuffer, bound);
    // With other glitches a picture is made anew, one after the other; until then it shows the garbage it has.
    if (!p_.corruptor().hasGraphics())
        for (auto& [name, t] : g.textures) if (t.garbage) { hc->fn.glDeleteTextures(1, &t.garbage); t.garbage = 0; t.version = 0; }
}

void Glitcher::breakBuffer(HostContext* hc, Group& g, const Layout& l, Kind kind, const Corruptor::Glitches& all) {
    const auto it = g.buffers.find(l.buffer);
    if (it == g.buffers.end() || it->second.was.empty()) return;
    Buffer& b = it->second;
    const size_t stride = l.stride ? size_t(l.stride) : sizeOf(l.type) * size_t(l.size);
    if (!stride) return;
    const size_t start = size_t(reinterpret_cast<uintptr_t>(l.data)) % stride;
    if (start >= b.was.size() || !b.done.insert({int64_t(start) << 32 | int64_t(stride), l.type << 8 | uint32_t(l.size) << 4 | uint32_t(kind)}).second) return;
    // All that was broken before in this buffer comes along: corners and picture may lie side by side in it.
    std::vector<uint8_t> now = b.was;
    for (const auto& [where, how] : b.done) {
        const size_t from = size_t(where >> 32), step = size_t(where & 0xFFFFFFFF);
        change(now.data() + from, now.size() - from, step, int(how >> 4 & 0xF), how >> 8, Kind(how & 0xF), all, l.buffer);
    }
    const uint32_t bound = uint32_t(hgGetInt(hc, 0x8894));
    if (bound != l.buffer) hc->fn.glBindBuffer(kArrayBuffer, l.buffer);
    hc->fn.glBufferSubData(kArrayBuffer, 0, intptr_t(now.size()), now.data());
    if (bound != l.buffer) hc->fn.glBindBuffer(kArrayBuffer, bound);
}

// Corners that the game hands over with each draw: the chip gets a changed copy of those that are drawn.
bool Glitcher::breakArray(HostContext* hc, Group& g, const Draw& d, Layout& l, Kind kind, const Corruptor::Glitches& all, uint32_t key, std::vector<uint8_t>& own) {
    if (!l.data || !sizeOf(l.type) || l.size < 2 || l.size > 4 || d.count < 3) return false;
    size_t last = 0;
    if (!d.type) last = size_t(d.first) + size_t(d.count) - 1;
    else {
        const auto* indices = static_cast<const uint8_t*>(d.indices);
        const size_t bytes = size_t(d.count) * sizeOf(d.type);
        if (const uint32_t buffer = uint32_t(hgGetInt(hc, 0x8895))) {
            const auto it = g.buffers.find(buffer);
            const size_t from = reinterpret_cast<uintptr_t>(indices);
            if (it == g.buffers.end() || from > it->second.was.size() || bytes > it->second.was.size() - from) return false;
            indices = it->second.was.data() + from;
        }
        if (!indices) return false;
        for (int i = 0; i < d.count; ++i) {
            uint32_t v = 0;
            std::memcpy(&v, indices + size_t(i) * sizeOf(d.type), sizeOf(d.type));
            last = std::max<size_t>(last, v);
        }
    }
    if (last > 100'000) return false;
    const size_t one = sizeOf(l.type) * size_t(l.size), stride = l.stride ? size_t(l.stride) : one;
    own.resize((last + 1) * one);
    const size_t first = d.type ? 0 : size_t(d.first);
    for (size_t i = first; i <= last; ++i) std::memcpy(own.data() + i * one, l.data + i * stride, one);
    return change(own.data() + first * one, own.size() - first * one, one, l.size, l.type, kind, all, key);
}

// ------------------------------------------------------------------ pictures ---

uint32_t Glitcher::garbageFor(HostContext* hc, Group& g, uint32_t name, const Corruptor::Glitches& all, uint32_t version) {
    const auto it = g.textures.find(name);
    if (it == g.textures.end() || !it->second.filled || it->second.width < 8 || it->second.height < 8) return 0;
    // One that gets a new picture again and again is a film, or the whole screen of a game that draws by itself.
    if (it->second.changes > 60) return 0;
    Texture& t = it->second;
    if (t.version == version) return t.garbage;
    const uint32_t chance = uint32_t(10 + 10 * p_.corruptor().strength());
    std::vector<uint32_t> hits;
    for (const Corruptor::Glitch& one : *all)
        if (one.kind == Kind::Picture) if (const uint32_t h = Corruptor::mix(one.seed, name); h % 100 < chance) hits.push_back(h);
    if (hits.empty()) {
        if (t.garbage) hc->fn.glDeleteTextures(1, &t.garbage);
        t.garbage = 0; t.version = version;
        return 0;
    }
    if (madeIn_ == p_.corruptor().frame()) return t.garbage;   // one with each picture: the game doesn't stand still
    madeIn_ = p_.corruptor().frame();
    t.version = version;
    const auto& gl = hc->fn;

    // What the texture shows. A chip gives back only the plain formats; for the others some of the game's memory does, as on a
    // real console where the wrong place in memory is drawn.
    int w = t.width, h = t.height;
    const uint32_t from = [&]() -> uint32_t {   // its own, or another one of the game's
        if (hits.back() >> 8 & 1) return name;
        std::vector<uint32_t> others;
        for (const auto& [n, o] : g.textures) if (o.filled && n != name && o.width >= 8 && o.height >= 8) others.push_back(n);
        if (others.empty()) return name;
        const uint32_t n = others[(hits.back() >> 12) % others.size()];
        w = g.textures[n].width; h = g.textures[n].height;
        return n;
    }();
    std::vector<uint8_t> rgba;
    const auto gen = gl.glGenFramebuffers ? gl.glGenFramebuffers : gl.glGenFramebuffersOES;
    const auto bind = gl.glBindFramebuffer ? gl.glBindFramebuffer : gl.glBindFramebufferOES;
    const auto attach = gl.glFramebufferTexture2D ? gl.glFramebufferTexture2D : gl.glFramebufferTexture2DOES;
    const auto check = gl.glCheckFramebufferStatus ? gl.glCheckFramebufferStatus : gl.glCheckFramebufferStatusOES;
    const auto drop = gl.glDeleteFramebuffers ? gl.glDeleteFramebuffers : gl.glDeleteFramebuffersOES;
    if (gen && bind && attach && check && drop && gl.glReadPixels && w <= kLargestGarbage && h <= kLargestGarbage) {
        const int32_t drawn = hgGetInt(hc, 0x8CA6), read = hc->readsOtherFbo ? hgGetInt(hc, 0x8CAA) : drawn;
        uint32_t fbo = 0;
        gen(1, &fbo);
        bind(kFramebuffer, fbo);
        attach(kFramebuffer, 0x8CE0, kTexture2D, from, 0);
        if (check(kFramebuffer) == 0x8CD5) {
            rgba.resize(size_t(w) * size_t(h) * 4);
            HostGL::TightPack tight(hc);
            gl.glReadPixels(0, 0, w, h, kRgba, kUByte, rgba.data());
            if (gl.glGetError()) rgba.clear();
        }
        bind(kFramebuffer, uint32_t(drawn));
        if (read != drawn) bind(0x8CA8, uint32_t(read));
        drop(1, &fbo);
    }
    if (rgba.empty()) {
        w = std::min(w, 128); h = std::min(h, 128);
        rgba.assign(size_t(w) * size_t(h) * 4, 0);
        const auto blocks = p_.heap().liveBlocks();
        for (size_t at = 0, tries = 0; at < rgba.size() && tries < 300 && !blocks.empty(); ++tries) {
            const auto [base, size] = blocks[Corruptor::mix(hits.back(), uint32_t(tries)) % blocks.size()];
            const size_t n = std::min<size_t>({size, rgba.size() - at, 8192});
            if (n < 256) continue;
            if (p_.mem().copyOut(base, rgba.data() + at, n, Memory::kProtRead)) at += n;
        }
        for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
    }
    const auto pixel = [&](size_t x, size_t y) { return rgba.data() + ((y % size_t(h)) * size_t(w) + x % size_t(w)) * 4; };
    for (const uint32_t hit : hits) {
        switch (hit >> 9 & 3) {
            case 0: {   // blocks of eight in the wrong places
                const size_t across = size_t(w) / 8, down = size_t(h) / 8;
                for (size_t b = 0; b < across * down; ++b) {
                    const uint32_t v = Corruptor::mix(hit, uint32_t(b));
                    if (v % 100 >= 35) continue;
                    const size_t o = (v >> 8) % (across * down);
                    for (size_t y = 0; y < 8; ++y) for (size_t x = 0; x < 8; ++x) for (size_t c = 0; c < 4; ++c)
                        std::swap(pixel(b % across * 8 + x, b / across * 8 + y)[c], pixel(o % across * 8 + x, o / across * 8 + y)[c]);
                }
                break;
            }
            case 1: {   // rows that begin somewhere else
                size_t shift = 0;
                std::vector<uint8_t> row(size_t(w) * 4);
                for (size_t y = 0; y < size_t(h); ++y) {
                    if (const uint32_t v = Corruptor::mix(hit, uint32_t(y / 4)); v % 100 < 40 && y % 4 == 0) shift = (v >> 8) % size_t(w);
                    for (size_t x = 0; x < size_t(w); ++x) std::memcpy(&row[x * 4], pixel(x + shift, y), 4);
                    std::memcpy(pixel(0, y), row.data(), row.size());
                }
                break;
            }
            case 2:   // the wrong table of colours, piece by piece
                for (size_t y = 0; y < size_t(h); ++y) for (size_t x = 0; x < size_t(w); ++x) {
                    const uint32_t v = Corruptor::mix(hit, uint32_t(y / 16) << 16 | uint32_t(x / 16));
                    if (v % 100 >= 50) continue;
                    uint8_t* const q = pixel(x, y);
                    const uint8_t a = q[3];
                    for (size_t c = 0; c < 3; ++c) q[c] = std::min(a, uint8_t((q[c] ^ (v >> (8 + c * 5))) * (1 + (v >> 24 & 3))));
                }
                break;
            default:   // a few lines, again and again down the picture
                for (size_t y = 0; y < size_t(h); ++y)
                    if (const uint32_t v = Corruptor::mix(hit, uint32_t(y / 24)); v % 100 < 50 && y % 24 > 2) std::memcpy(pixel(0, y), pixel(0, y - y % 24 + y % 3), size_t(w) * 4);
        }
    }
    const int32_t bound = hgGetInt(hc, 0x8069);
    int32_t set[4] = {0x2601, 0x2601, 0x812F, 0x812F};   // smaller, larger, across, down
    static constexpr uint32_t kSet[] = {0x2801, 0x2800, 0x2802, 0x2803};
    gl.glBindTexture(kTexture2D, name);
    if (gl.glGetTexParameteriv) for (int i = 0; i < 4; ++i) gl.glGetTexParameteriv(kTexture2D, kSet[i], &set[i]);
    if (set[0] >= 0x2700) set[0] = set[0] & 1 ? 0x2601 : 0x2600;   // it has no smaller sizes
    const auto isPower = [](int v) { return (v & (v - 1)) == 0; };
    if (!isPower(w) || !isPower(h)) set[2] = set[3] = 0x812F;
    if (!t.garbage) gl.glGenTextures(1, &t.garbage);
    gl.glBindTexture(kTexture2D, t.garbage);
    for (int i = 0; i < 4; ++i) gl.glTexParameteri(kTexture2D, kSet[i], set[i]);
    {
        HostGL::TightUnpack tight(hc);
        gl.glTexImage2D(kTexture2D, 0, int32_t(kRgba), w, h, 0, kRgba, kUByte, rgba.data());
    }
    gl.glBindTexture(kTexture2D, uint32_t(bound));
    return t.garbage;
}

// ------------------------------------------------------------------ each draw ---

void Glitcher::draws(HostContext* hc, const Draw& d, const std::function<void()>& work) {
    std::unique_lock lk(mu_);
    const Corruptor& c = p_.corruptor();
    const uint32_t version = c.version();
    Group& g = groups_[hc->guestSharegroup];
    if (!c.hasGraphics() && g.version == version) { lk.unlock(); work(); return; }
    std::optional<HostGL::GuestErrorScope> quiet;
    quiet.emplace(hc);
    const auto all = c.glitches();
    Held& held = held_[hc];
    if (g.version != version) { putBack(hc, g); g.version = version; }
    bool models = false, skins = false, pictures = false;
    for (const auto& one : *all) { models |= one.kind == Kind::Model; skins |= one.kind == Kind::Skin; pictures |= one.kind == Kind::Picture; }

    if (const uint32_t now = c.frame(); g.frame != now) { g.frame = now; g.drawsBefore = std::exchange(g.drawsNow, 0); }
    ++g.drawsNow;

    std::vector<uint32_t> swapped;   // units
    const uint32_t key = held.unit[0];
    if (pictures) {
        for (uint32_t i = 0; i < 4; ++i) {
            const uint32_t garbage = held.unit[i] ? garbageFor(hc, g, held.unit[i], all, version) : 0;
            if (!garbage) continue;
            if (i != held.active) hc->fn.glActiveTexture(0x84C0 + i);
            hc->fn.glBindTexture(kTexture2D, garbage);
            if (i != held.active) hc->fn.glActiveTexture(0x84C0 + held.active);
            swapped.push_back(i);
        }
    }

    Layout layouts[2];
    std::vector<uint8_t> own[2];
    bool changed[2] = {};
    const bool shaders = hc->api >= 2 && !hc->gles1 && !hc->desktop;
    const uint32_t array = uint32_t(hgGetInt(hc, 0x8894));
    // A game that draws by itself and shows it as one picture: broken corners would only take the screen away.
    const auto shown = g.textures.find(key);
    const bool film = (shown != g.textures.end() && shown->second.changes > 60) || (d.count <= 6 && g.drawsBefore <= 4);
    if ((models || skins) && !film) {
        if (shaders) {
            if (const uint32_t program = uint32_t(hgGetInt(hc, 0x8B8D)); program && hc->fn.glGetActiveAttrib) {
                const auto [corners, picture] = namesOf(hc, held, program);
                layouts[0] = attribute(hc, corners); layouts[1] = attribute(hc, picture);
            }
        } else { layouts[0] = held.corners; layouts[1] = held.picture; }
        for (int i = 0; i < 2; ++i) {
            Layout& l = layouts[i];
            if (!(i ? skins : models) || !l.on) continue;
            const Kind kind = i ? Kind::Skin : Kind::Model;
            if (l.buffer) { breakBuffer(hc, g, l, kind, all); continue; }
            changed[i] = breakArray(hc, g, d, l, kind, all, key, own[i]);
        }
    }
    const auto point = [&](int i, bool mine) {
        const Layout& l = layouts[i];
        const void* const at = mine ? own[i].data() : l.data;
        const int stride = mine ? 0 : l.stride;
        if (l.location >= 0) hc->fn.glVertexAttribPointer(uint32_t(l.location), l.size, l.type, l.normalized, stride, at);
        else if (i) hc->fn.glTexCoordPointer(l.size, l.type, stride, at);
        else hc->fn.glVertexPointer(l.size, l.type, stride, at);
    };
    const bool any = changed[0] || changed[1];
    const auto pointAll = [&](bool mine) {
        if (!any) return;
        if (array) hc->fn.glBindBuffer(kArrayBuffer, 0);
        for (int i = 0; i < 2; ++i) if (changed[i]) point(i, mine);
        if (array) hc->fn.glBindBuffer(kArrayBuffer, array);
    };
    pointAll(true);
    quiet.reset();
    lk.unlock();
    work();
    lk.lock();
    if (!any && swapped.empty()) return;
    HostGL::GuestErrorScope after(hc);
    pointAll(false);
    for (const uint32_t i : swapped) {
        if (i != held.active) hc->fn.glActiveTexture(0x84C0 + i);
        hc->fn.glBindTexture(kTexture2D, held.unit[i]);
        if (i != held.active) hc->fn.glActiveTexture(0x84C0 + held.active);
    }
}

} // namespace Hydrogen::Runtime
