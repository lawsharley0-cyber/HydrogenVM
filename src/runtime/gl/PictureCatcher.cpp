// HydrogenVM — "Catch pictures" (see PictureCatcher.hpp).
#include "runtime/gl/PictureCatcher.hpp"
#include "runtime/Process.hpp"
#include "runtime/gl/HostGLInternal.hpp"
#include "runtime/graphics/Graphics.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <utility>

namespace fs = std::filesystem;
namespace Hydrogen::Runtime {

using HostGL::HostContext;

namespace {

constexpr uint32_t kTexture2D = 0x0DE1, kRgba = 0x1908, kUnsignedByte = 0x1401, kFramebuffer = 0x8D40;
constexpr size_t kMostHeld = 48u << 20;

uint64_t contentOf(const uint8_t* p, size_t n, int width, int height) {
    constexpr uint64_t kOdd = 0x9E3779B97F4A7C15ull;
    uint64_t h[4] = {uint64_t(width) << 32 | uint32_t(height), n, kOdd, ~kOdd};
    size_t i = 0;
    const auto mix = [](uint64_t a, uint64_t v) { a = (a ^ v) * 0xD6E8FEB86659FD93ull; return a ^ a >> 32; };
    for (; i + 32 <= n; i += 32)
        for (int k = 0; k < 4; ++k) { uint64_t v; std::memcpy(&v, p + i + size_t(k) * 8, 8); h[k] = mix(h[k], v); }
    for (; i < n; ++i) h[0] = mix(h[0], p[i]);
    uint64_t all = 0;
    for (const uint64_t v : h) all = mix(all, v);
    return all ? all : 1;
}

// A picture in another size: each pixel is what lies under it, all of it. Colours are weighted with their alpha already.
Pixels resized(const Pixels& from, int width, int height) {
    if (from.width == width && from.height == height) return from;
    Pixels to;
    to.width = width; to.height = height;
    to.rgba.resize(size_t(width) * size_t(height) * 4);
    for (int y = 0; y < height; ++y) {
        const int y0 = int(int64_t(y) * from.height / height), y1 = std::max(y0 + 1, int(int64_t(y + 1) * from.height / height));
        for (int x = 0; x < width; ++x) {
            const int x0 = int(int64_t(x) * from.width / width), x1 = std::max(x0 + 1, int(int64_t(x + 1) * from.width / width));
            uint32_t sum[4] = {}, n = 0;
            for (int yy = y0; yy < y1; ++yy) for (int xx = x0; xx < x1; ++xx, ++n)
                for (int c = 0; c < 4; ++c) sum[c] += from.rgba[(size_t(yy) * size_t(from.width) + size_t(xx)) * 4 + size_t(c)];
            for (int c = 0; c < 4; ++c) to.rgba[(size_t(y) * size_t(width) + size_t(x)) * 4 + size_t(c)] = uint8_t((sum[c] + n / 2) / n);
        }
    }
    return to;
}
void straighten(std::vector<uint8_t>& rgba) {
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        const uint32_t a = rgba[i + 3];
        if (a && a < 255) for (size_t c = 0; c < 3; ++c) rgba[i + c] = uint8_t(std::min(255u, (rgba[i + c] * 255u + a / 2) / a));
    }
}
bool isPremultiplied(const std::vector<uint8_t>& rgba) {
    bool sees = false;   // through it
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        if (rgba[i] > rgba[i + 3] || rgba[i + 1] > rgba[i + 3] || rgba[i + 2] > rgba[i + 3]) return false;
        sees |= rgba[i + 3] < 255;
    }
    return sees;
}
bool keep(const fs::path& to, const void* data, size_t size) {   // all of it or nothing
    fs::path next = to;
    next += ".new";
    std::ofstream file(next, std::ios::binary);
    file.write(static_cast<const char*>(data), std::streamsize(size));
    file.close();
    std::error_code ec;
    if (file) { fs::rename(next, to, ec); if (!ec) return true; }
    fs::remove(next, ec);
    return false;
}
bool isKey(const std::string& name) {
    return name.size() > 17 && name[16] == '-' && std::all_of(name.begin(), name.begin() + 16, [](char c) { return std::isxdigit(uint8_t(c)); });
}

} // namespace

std::string PictureCatcher::keyOf(uint64_t id, int width, int height) {
    char text[64];
    std::snprintf(text, sizeof text, "%016llx-%dx%d", static_cast<unsigned long long>(id), width, height);
    return text;
}

// ------------------------------------------------------------------ what the game does ---

bool PictureCatcher::uploads(HostContext* hc, uint32_t name, const Upload& up) { return uploads(hc, name, up, up.width, up.height); }

bool PictureCatcher::uploads(HostContext* hc, uint32_t name, const Upload& up, int fullWidth, int fullHeight) {
    if (size_t(up.level) >= std::tuple_size_v<decltype(Texture::level)>) return false;
    std::unique_lock lk(mu_);
    if (textures_.size() >= 20'000) return false;
    Texture& t = textures_[uint64_t(hc->guestSharegroup) << 32 | name];
    const auto level = size_t(up.level);
    if (!up.level) {
        // One that gets a new picture again and again is a film or a drawing of the game's own.
        if (t.level[0] && up.data && t.fullWidth == fullWidth && t.fullHeight == fullHeight && !t.changing) t.changing = true;
        else if (t.level[0]) t = {};
        t.width = up.width; t.height = up.height;
        t.fullWidth = fullWidth; t.fullHeight = fullHeight;
        t.hasColour = up.format != 0x1906 && up.format != 0x1909 && up.format != 0x190A;   // letters and shadows have only one
        t.level[0] = 0;
        t.shown = 0;
    }
    t.context = hc->guestContext; t.name = name;
    if (t.changing || !up.data || !up.bytes || (!up.level && (up.width < 4 || up.height < 4))) return false;
    t.level[level] = contentOf(up.data, up.bytes, up.width, up.height);
    if (up.level && t.shown) {   // the smaller sizes of a picture that isn't the game's any more
        for (const auto& [id, swap] : swaps_) if (swap->stamp == t.shown) {
            const auto picture = pictureOf(*swap);
            if (picture) put(*hc, t, *picture, swap->premultiplied, up.level);
            return picture != nullptr;
        }
        return false;
    }
    if (up.level) return false;
    const auto swap = swaps_.find(t.level[0]);
    if (swap == swaps_.end()) return false;
    const auto picture = pictureOf(*swap->second);
    if (!picture) return false;
    put(*hc, t, *picture, swap->second->premultiplied, 0);
    t.shown = swap->second->stamp;
    return true;
}

bool PictureCatcher::uploadsPart(HostContext* hc, uint32_t name, bool whole, const Upload& up) {
    int fullWidth = 0, fullHeight = 0;
    {
        std::lock_guard lk(mu_);
        const auto it = textures_.find(uint64_t(hc->guestSharegroup) << 32 | name);
        if (it == textures_.end()) return false;
        Texture& t = it->second;
        // Chips of that time wanted sides of 256, 512 or 1024, so many games lay a picture into the corner of such a texture. A
        // much smaller one is the first of many: letters, one after the other.
        const bool isFirst = whole && !up.level && !t.level[0] && int64_t(up.width) * up.height * 8 >= int64_t(t.fullWidth) * t.fullHeight && !t.changing;
        if (!isFirst) {
            // The player's picture stays: the game would draw a piece of its own into it, in a format that isn't there.
            if (t.shown) return true;
            if (!up.level) t.changing = t.changing || t.level[0] != 0 || !whole;
            return false;
        }
        fullWidth = t.fullWidth; fullHeight = t.fullHeight;
    }
    return uploads(hc, name, up, fullWidth, fullHeight);
}

void PictureCatcher::binds(uint32_t sharegroup, uint32_t texture) {
    std::lock_guard lk(mu_);
    if (const auto it = textures_.find(uint64_t(sharegroup) << 32 | texture); it != textures_.end()) it->second.onScreen = true;
}

void PictureCatcher::deletes(uint32_t sharegroup, uint32_t texture) {
    std::lock_guard lk(mu_);
    textures_.erase(uint64_t(sharegroup) << 32 | texture);
}

void PictureCatcher::forget(uint32_t sharegroup) {
    std::lock_guard lk(mu_);
    std::erase_if(textures_, [&](const auto& one) { return uint32_t(one.first >> 32) == sharegroup; });
}

// A game that draws everything with one texture never binds it anew. So what it holds is on the screen as well, and since a
// context sees what another one put into a texture only then, that is done here.
void PictureCatcher::framed(HostContext* hc) {
    if (!rebind_.load(std::memory_order_relaxed) && !asksHeld_.load(std::memory_order_relaxed)) return;
    const bool rebinds = rebind_.exchange(false), asks = asksHeld_.exchange(false);
    const auto& gl = hc->fn;
    if (!gl.glBindTexture || !gl.glActiveTexture || !gl.glGetIntegerv) return;
    HostGL::GuestErrorScope quiet(hc);
    const int32_t unit = HostGL::hgGetInt(hc, 0x84E0);   // ACTIVE_TEXTURE
    for (uint32_t i = 0; i < 8; ++i) {
        gl.glActiveTexture(0x84C0 + i);
        const int32_t bound = HostGL::hgGetInt(hc, 0x8069);
        if (!bound) continue;
        if (asks) binds(hc->guestSharegroup, uint32_t(bound));
        if (!rebinds) continue;
        gl.glBindTexture(kTexture2D, 0);
        gl.glBindTexture(kTexture2D, uint32_t(bound));
    }
    gl.glActiveTexture(uint32_t(unit));
}

// ------------------------------------------------------------------ what the player does ---

void PictureCatcher::watch() {
    std::lock_guard lk(mu_);
    for (auto& [at, t] : textures_) t.onScreen = false;
    watching_ = true;
    asksHeld_ = true;
}

bool PictureCatcher::inOwnContext(const std::function<void(HostContext&)>& work) {
    // Textures of one group at a time. Games have one; a second one belongs to a video or an advert.
    std::map<uint32_t, size_t> groups;
    { std::lock_guard lk(mu_); for (const auto& [at, t] : textures_) ++groups[uint32_t(at >> 32)]; }
    bool any = false;
    for (const auto& [group, n] : groups) {
        any |= HostGL::inOwnContext(p_, group, [&](HostContext& own) {
            own.guestSharegroup = group;
            work(own);
            if (const uint32_t program = std::exchange(own.currentProgram, 0)) {   // the game's textures keep it alive otherwise
                own.fn.glUseProgram(0);
                own.fn.glDeleteProgram(program);
            }
        });
    }
    return any;
}

// Draws a texture into a picture of our own. That works for every format that the chip can show, compressed ones too.
Pixels PictureCatcher::read(HostContext& own, const Texture& t, int width, int height) {
    auto& gl = own.fn;
    Pixels out;
    const bool shaders = own.api >= 2 && !own.desktop && gl.glCreateProgram;
    const auto genFbo = gl.glGenFramebuffers ? gl.glGenFramebuffers : gl.glGenFramebuffersOES;
    const auto bindFbo = gl.glBindFramebuffer ? gl.glBindFramebuffer : gl.glBindFramebufferOES;
    const auto attach = gl.glFramebufferTexture2D ? gl.glFramebufferTexture2D : gl.glFramebufferTexture2DOES;
    const auto check = gl.glCheckFramebufferStatus ? gl.glCheckFramebufferStatus : gl.glCheckFramebufferStatusOES;
    const auto dropFbo = gl.glDeleteFramebuffers ? gl.glDeleteFramebuffers : gl.glDeleteFramebuffersOES;
    if (!genFbo || !bindFbo || !attach || !check || !dropFbo || !gl.glReadPixels || !gl.glTexImage2D) return out;
    if (shaders && !own.currentProgram) {
        const char* vertex = "attribute vec2 corner; varying vec2 at; void main() { at = corner * 0.5 + 0.5; gl_Position = vec4(corner, 0.0, 1.0); }";
        const char* fragment = "precision mediump float; varying vec2 at; uniform sampler2D game; void main() { gl_FragColor = texture2D(game, at); }";
        const uint32_t program = gl.glCreateProgram();
        for (int i = 0; i < 2; ++i) {
            const uint32_t shader = gl.glCreateShader(i ? 0x8B30 : 0x8B31);
            const char* source = i ? fragment : vertex;
            gl.glShaderSource(shader, 1, &source, nullptr);
            gl.glCompileShader(shader);
            gl.glAttachShader(program, shader);
            gl.glDeleteShader(shader);   // with the program
        }
        gl.glBindAttribLocation(program, 0, "corner");
        gl.glLinkProgram(program);
        int32_t linked = 0;
        gl.glGetProgramiv(program, 0x8B82, &linked);
        if (!linked) { gl.glDeleteProgram(program); return out; }
        own.currentProgram = program;
        gl.glUseProgram(program);
    }
    if (!own.readFbo) genFbo(1, &own.readFbo);
    uint32_t target = 0;
    gl.glGenTextures(1, &target);
    gl.glBindTexture(kTexture2D, target);
    gl.glTexParameteri(kTexture2D, 0x2801, 0x2600);
    gl.glTexParameteri(kTexture2D, 0x2800, 0x2600);
    gl.glTexParameteri(kTexture2D, 0x2802, 0x812F);
    gl.glTexParameteri(kTexture2D, 0x2803, 0x812F);
    gl.glTexImage2D(kTexture2D, 0, int32_t(kRgba), width, height, 0, kRgba, kUnsignedByte, nullptr);
    bindFbo(kFramebuffer, own.readFbo);
    attach(kFramebuffer, 0x8CE0, kTexture2D, target, 0);
    if (check(kFramebuffer) == 0x8CD5) {
        gl.glViewport(0, 0, int(int64_t(width) * t.fullWidth / t.width), int(int64_t(height) * t.fullHeight / t.height));   // what lies around the picture falls outside
        gl.glDisable(0x0BE2);   // no blending: the alpha counts too
        gl.glBindTexture(kTexture2D, t.name);
        static const float kCorners[] = {-1, -1, 3, -1, -1, 3}, kAt[] = {0, 0, 2, 0, 0, 2};
        if (shaders) {
            gl.glVertexAttribPointer(0, 2, 0x1406, 0, 0, kCorners);
            gl.glEnableVertexAttribArray(0);
        } else {
            gl.glEnable(kTexture2D);
            gl.glTexEnvi(0x2300, 0x2200, 0x1E01);   // the texture and nothing else
            gl.glVertexPointer(2, 0x1406, 0, kCorners);
            gl.glEnableClientState(0x8074);
            gl.glTexCoordPointer(2, 0x1406, 0, kAt);
            gl.glEnableClientState(0x8078);
        }
        gl.glDrawArrays(4, 0, 3);
        out.width = width; out.height = height;
        out.rgba.resize(size_t(width) * size_t(height) * 4);
        gl.glPixelStorei(0x0D05, 4);
        gl.glReadPixels(0, 0, width, height, kRgba, kUnsignedByte, out.rgba.data());
    }
    attach(kFramebuffer, 0x8CE0, kTexture2D, 0, 0);
    gl.glDeleteTextures(1, &target);
    return out;
}

std::vector<PictureCatcher::Caught> PictureCatcher::look() {
    watching_ = false;
    std::vector<Caught> all;
    p_.whilePaused([&] {
        inOwnContext([&](HostContext& own) {
            std::vector<Texture> here;
            std::map<uint64_t, bool> swapped;
            {
                std::lock_guard lk(mu_);
                std::map<uint64_t, size_t> known;   // a game may have loaded the same picture twice
                for (const auto& [at, t] : textures_) {
                    if (uint32_t(at >> 32) != own.guestSharegroup || t.changing || !t.level[0] || !t.hasColour || t.width < 16 || t.height < 16) continue;
                    if (const auto twin = known.find(t.level[0]); twin != known.end()) { here[twin->second].onScreen |= t.onScreen; continue; }
                    known[t.level[0]] = here.size();
                    here.push_back(t);
                }
            }
            std::stable_sort(here.begin(), here.end(), [](const Texture& a, const Texture& b) {
                return a.onScreen != b.onScreen ? a.onScreen : int64_t(a.width) * a.height > int64_t(b.width) * b.height;
            });
            for (const Texture& t : here) {
                if (all.size() >= kMostCaught) break;
                const int longest = std::max(t.width, t.height), side = std::min(kSmall, longest);
                Caught one{keyOf(t.level[0], t.width, t.height), t.width, t.height, t.onScreen, t.shown != 0, {}};
                one.small = read(own, t, std::max(1, t.width * side / longest), std::max(1, t.height * side / longest));
                if (!one.small.empty()) all.push_back(std::move(one));
            }
        });
        p_.logf(LogLevel::Info, "Pictures: the game has %zu that can be swapped", all.size());
    });
    return all;
}

bool PictureCatcher::save(const std::string& key) {
    const fs::path folder = p_.config().pictureSwaps;
    if (folder.empty()) return false;
    bool done = false;
    p_.whilePaused([&] {
        inOwnContext([&](HostContext& own) {
            if (done) return;
            Texture t;
            {
                std::lock_guard lk(mu_);
                const auto it = std::find_if(textures_.begin(), textures_.end(), [&](const auto& e) {
                    return uint32_t(e.first >> 32) == own.guestSharegroup && e.second.level[0] && keyOf(e.second.level[0], e.second.width, e.second.height) == key;
                });
                if (it == textures_.end()) return;
                t = it->second;
            }
            std::error_code ec;
            const fs::path was = folder / (key + "-was.png");
            if (fs::exists(was, ec)) { done = true; return; }   // and what is in the texture now may be the player's own
            if (t.shown) return;
            Pixels picture = read(own, t, t.width, t.height);
            if (picture.empty()) return;
            const bool premultiplied = isPremultiplied(picture.rgba);
            Graphics::Image image;
            image.width = picture.width; image.height = picture.height;
            image.rgba = std::move(picture.rgba);
            if (!premultiplied)
                for (size_t i = 0; i + 3 < image.rgba.size(); i += 4) for (size_t c = 0; c < 3; ++c) image.rgba[i + c] = uint8_t((image.rgba[i + c] * image.rgba[i + 3] + 127) / 255);
            const auto png = Graphics::encodePng(image);
            fs::create_directories(folder, ec);
            // A game may load only a smaller size of the picture when there is little memory: these are the same one.
            std::ostringstream about;
            about << (premultiplied ? "premultiplied" : "straight") << "\n";
            for (size_t i = 0; i < t.level.size(); ++i)
                if (t.level[i] && (t.width >> i) >= 16 && (t.height >> i) >= 16) { char id[24]; std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(t.level[i])); about << id << "\n"; }
            // The picture comes last: where it is, all of it is there.
            const std::string text = about.str();
            done = keep(folder / (key + ".txt"), text.data(), text.size()) && keep(was, png.data(), png.size());
        });
    });
    return done;
}

void PictureCatcher::readFolder() {
    std::unordered_map<uint64_t, std::shared_ptr<Swap>> next;
    std::error_code ec;
    const fs::path folder = p_.config().pictureSwaps;
    if (!folder.empty() && fs::is_directory(folder, ec))
        for (const auto& file : fs::directory_iterator(folder, ec)) {
            const std::string name = file.path().filename().string();
            if (file.path().extension() != ".png" || !isKey(name) || name.ends_with("-was.png")) continue;
            auto swap = std::make_shared<Swap>();
            swap->key = name.substr(0, name.size() - 4);
            const uint64_t main = std::strtoull(swap->key.substr(0, 16).c_str(), nullptr, 16);
            const auto size = fs::file_size(file.path(), ec);
            const auto time = fs::last_write_time(file.path(), ec).time_since_epoch().count();
            swap->stamp = (main ^ uint64_t(size) * 0x9E3779B97F4A7C15ull ^ uint64_t(time)) | 1;
            if (const auto old = swaps_.find(main); old != swaps_.end() && old->second->stamp == swap->stamp) swap->picture = old->second->picture;
            std::ifstream about(folder / (swap->key + ".txt"));
            std::string line;
            if (std::getline(about, line)) swap->premultiplied = line == "premultiplied";
            next[main] = swap;
            while (std::getline(about, line)) if (const uint64_t id = std::strtoull(line.c_str(), nullptr, 16)) next.try_emplace(id, swap);
        }
    swaps_ = std::move(next);
    held_ = 0;
    std::set<const Pixels*> once;
    for (const auto& [id, swap] : swaps_) if (swap->picture && once.insert(swap->picture.get()).second) held_ += swap->picture->rgba.size();
}

std::shared_ptr<Pixels> PictureCatcher::pictureOf(Swap& swap) {
    if (swap.picture) return swap.picture;
    std::ifstream file(fs::path(p_.config().pictureSwaps) / (swap.key + ".png"), std::ios::binary);
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
    const auto image = bytes.empty() ? nullptr : Graphics::decodeImage(bytes.data(), bytes.size());
    if (!image || image->width <= 0 || image->height <= 0) return nullptr;
    auto picture = std::make_shared<Pixels>();
    picture->width = image->width; picture->height = image->height;
    picture->rgba = std::move(image->rgba);
    if (held_ + picture->rgba.size() <= kMostHeld) { held_ += picture->rgba.size(); swap.picture = picture; }   // the others are read again
    return picture;
}

void PictureCatcher::put(HostContext& hc, Texture& t, const Pixels& picture, bool premultiplied, int onlyLevel) {
    HostGL::GuestErrorScope quiet(&hc);
    HostGL::TightUnpack tight(&hc);
    for (int level = 0; level < int(t.level.size()); ++level) {
        if (onlyLevel >= 0 ? level != onlyLevel : !t.level[size_t(level)]) continue;
        Pixels sized = resized(picture, std::max(1, t.width >> level), std::max(1, t.height >> level));
        if (!premultiplied) straighten(sized.rgba);
        if (!level && (t.fullWidth > t.width || t.fullHeight > t.height)) {
            Pixels full;
            full.width = t.fullWidth; full.height = t.fullHeight;
            full.rgba.resize(size_t(full.width) * size_t(full.height) * 4);
            for (int y = 0; y < sized.height; ++y) std::memcpy(&full.rgba[size_t(y) * size_t(full.width) * 4], &sized.rgba[size_t(y) * size_t(sized.width) * 4], size_t(sized.width) * 4);
            sized = std::move(full);
        }
        hc.fn.glTexImage2D(kTexture2D, level, int32_t(kRgba), sized.width, sized.height, 0, kRgba, kUnsignedByte, sized.rgba.data());
    }
}

size_t PictureCatcher::reload() {
    { std::lock_guard lk(mu_); readFolder(); if (textures_.empty()) return 0; }
    size_t changed = 0;
    p_.whilePaused([&] {
        inOwnContext([&](HostContext& own) {
            std::lock_guard lk(mu_);
            for (auto& [at, t] : textures_) {
                if (uint32_t(at >> 32) != own.guestSharegroup || !t.level[0] || t.changing) continue;
                const auto it = swaps_.find(t.level[0]);
                const uint64_t wanted = it == swaps_.end() ? 0 : it->second->stamp;
                if (wanted == t.shown) continue;
                own.fn.glBindTexture(kTexture2D, t.name);
                int32_t filter = 0;
                if (own.fn.glGetTexParameteriv) own.fn.glGetTexParameteriv(kTexture2D, 0x2801, &filter);   // TEXTURE_MIN_FILTER
                if (wanted) {
                    const auto picture = pictureOf(*it->second);
                    if (!picture) continue;
                    put(own, t, *picture, it->second->premultiplied, -1);
                } else {   // the game's own again
                    const std::string key = keyOf(t.level[0], t.width, t.height);
                    Swap back{key + "-was", false, 0, nullptr};
                    std::ifstream about(fs::path(p_.config().pictureSwaps) / (key + ".txt"));
                    std::string line;
                    if (std::getline(about, line)) back.premultiplied = line == "premultiplied";
                    const auto picture = pictureOf(back);
                    if (back.picture) held_ -= picture->rgba.size();
                    if (!picture) continue;   // with the next start then
                    put(own, t, *picture, back.premultiplied, -1);
                }
                // It uses smaller sizes that the game never gave: the chip made them out of the large one, and does so again.
                const auto generate = own.fn.glGenerateMipmap ? own.fn.glGenerateMipmap : own.fn.glGenerateMipmapOES;
                if (filter >= 0x2700 && !t.level[1] && generate) generate(kTexture2D);
                t.shown = wanted;
                ++changed;
            }
        });
        rebind_ = true;
    });
    return changed;
}

} // namespace Hydrogen::Runtime
