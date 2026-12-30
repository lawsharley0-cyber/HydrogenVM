// "Catch pictures" (runtime/gl/PictureCatcher.hpp) on a real graphics driver, and what chaos mode does to a game's picture
// (runtime/gl/ScreenEffect.hpp) and sound (runtime/audio/SoundEffect.hpp).
#include "runtime/Process.hpp"
#include "runtime/audio/SoundEffect.hpp"
#include "runtime/gl/HostGL.hpp"
#include "runtime/gl/HostGLInternal.hpp"
#include "runtime/gl/PictureCatcher.hpp"
#include "runtime/gl/ScreenEffect.hpp"
#include "runtime/graphics/Graphics.hpp"
#include "runtime/objc/ObjC.hpp"

#include <array>
#include <new>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <thread>
#include <unistd.h>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;
namespace fs = std::filesystem;

namespace {

using Check = std::function<void(bool, const char*)>;
constexpr uint32_t k2D = 0x0DE1, kRgba = 0x1908, kByte = 0x1401;

struct Game {
    fs::path home, folder;
    Process p;
    CPU::Cpu& cpu;
    uint32_t context = 0, buffer;
    explicit Game(const fs::path& home, std::shared_ptr<HostGL::Platform> egl, int api = 2)
        : Game(home, config(home, std::move(egl)), api) {}
    Game(const fs::path& home, ProcessConfig cfg, int api)
        : home(home), folder(home / "pictures"), p(std::move(cfg)), cpu(p.mainThread().cpu) {
        p.mainThread().stackBase = p.heap().allocZeroed(65536);
        p.mainThread().stackSize = 65536;
        cpu.r[CPU::kSP] = p.mainThread().stackBase + 65536 - 1024;
        buffer = p.heap().allocZeroed(1u << 20);
        auto& r = ObjC::rt(p);
        const auto cls = r.getClass("EAGLContext");
        context = uint32_t(r.send(cpu, ObjC::id(r.send(cpu, ObjC::id(cls), r.selAlloc)), "initWithAPI:", {uint32_t(api)}));
        r.send(cpu, ObjC::id(cls), "setCurrentContext:", {context});
        p.pictures().reload();   // Process::run does that
    }
    static ProcessConfig config(const fs::path& home, std::shared_ptr<HostGL::Platform> egl) {
        fs::create_directories(home);
        ProcessConfig cfg;
        cfg.homePath = home.string();
        cfg.pictureSwaps = (home / "pictures").string();
        cfg.hostGL = std::move(egl);
        cfg.log = [](LogLevel, const std::string&) {};
        return cfg;
    }
    void gl(const char* name, std::initializer_list<uint32_t> args) { p.callGuest(cpu, *p.lookupSymbol(std::string("_") + name), args); }
    HostGL::HostContext* host() { return HostGL::currentHostContext(); }
    uint32_t texture() { gl("glGenTextures", {1, buffer}); const uint32_t name = p.mem().read<uint32_t>(buffer); gl("glBindTexture", {k2D, name}); return name; }
    void filters() { gl("glTexParameteri", {k2D, 0x2801, 0x2600}); gl("glTexParameteri", {k2D, 0x2800, 0x2600}); }
    void image(int level, int w, int h, uint32_t format, uint32_t type, const std::vector<uint8_t>& data) {
        p.mem().copyIn(buffer, data.data(), data.size());
        gl("glTexImage2D", {k2D, uint32_t(level), format, uint32_t(w), uint32_t(h), 0, format, type, data.empty() ? 0 : buffer});
    }
    // What the game would draw with it now.
    std::vector<uint8_t> shown(uint32_t name, int w, int h, int level = 0) {
        const auto& f = host()->fn;
        uint32_t fbo = 0;
        f.glGenFramebuffers(1, &fbo);
        f.glBindFramebuffer(0x8D40, fbo);
        f.glFramebufferTexture2D(0x8D40, 0x8CE0, k2D, name, level);
        std::vector<uint8_t> out(size_t(w) * size_t(h) * 4);
        if (f.glCheckFramebufferStatus(0x8D40) == 0x8CD5) f.glReadPixels(0, 0, w, h, kRgba, kByte, out.data());
        f.glBindFramebuffer(0x8D40, 0);
        f.glDeleteFramebuffers(1, &fbo);
        return out;
    }
    template <class Work> auto paused(Work work) {
        decltype(work()) result{};
        p.setBackgrounded(true);
        p.enterBackground();
        std::thread player([&] { result = work(); p.enterForeground(); });
        p.waitWhileBackgrounded();
        player.join();
        return result;
    }
};

std::vector<uint8_t> plain(int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    std::vector<uint8_t> v(size_t(w) * size_t(h) * 4);
    for (size_t i = 0; i < v.size(); i += 4) { v[i] = r; v[i + 1] = g; v[i + 2] = b; v[i + 3] = a; }
    return v;
}
std::vector<uint8_t> hero(int w, int h) {   // a red half and a blue one, half of it seen through
    auto v = plain(w, h, 200, 30, 20);
    for (int y = 0; y < h; ++y) for (int x = w / 2; x < w; ++x) { const uint8_t c[] = {10, 40, 220, uint8_t(y < h / 2 ? 255 : 90)}; std::memcpy(&v[(size_t(y) * size_t(w) + size_t(x)) * 4], c, 4); }
    return v;
}
void write(const fs::path& to, const std::vector<uint8_t>& rgba, int w, int h) {
    Graphics::Image image;
    image.width = w; image.height = h; image.rgba = rgba;
    const auto png = Graphics::encodePng(image);
    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
}
bool is(const std::vector<uint8_t>& v, size_t at, int r, int g, int b, int off = 2) {
    return at * 4 + 3 < v.size() && std::abs(v[at * 4] - r) <= off && std::abs(v[at * 4 + 1] - g) <= off && std::abs(v[at * 4 + 2] - b) <= off;
}

void pictures(const Check& check, const std::shared_ptr<HostGL::Platform>& egl) {
    const fs::path home = fs::temp_directory_path() / ("hvm-pictures-" + std::to_string(::getpid()));
    fs::remove_all(home);
    std::string key;
    {
        Game g(home, egl);
        if (!g.host()) { check(false, "pictures: the game has a context"); return; }
        const uint32_t hero1 = g.texture();
        g.filters();
        g.image(0, 64, 32, kRgba, kByte, hero(64, 32));
        g.image(1, 32, 16, kRgba, kByte, hero(32, 16));
        const uint32_t small = g.texture();   // 16 bits a pixel, and an odd length of its rows
        g.filters();
        g.image(0, 17, 17, 0x1907, 0x8363, std::vector<uint8_t>(36 * 17, 0xFF));
        g.texture(); g.image(0, 32, 32, 0x1906, kByte, std::vector<uint8_t>(32 * 32, 9));       // letters
        const uint32_t film = g.texture();
        g.filters();
        g.image(0, 64, 64, kRgba, kByte, plain(64, 64, 1, 2, 3));
        g.image(0, 64, 64, kRgba, kByte, plain(64, 64, 4, 5, 6));
        const uint32_t later = g.texture();   // its place first, and then what is in it
        g.filters();
        g.image(0, 32, 32, kRgba, kByte, {});
        { const auto green = plain(32, 32, 20, 160, 30); g.p.mem().copyIn(g.buffer, green.data(), green.size()); }
        g.gl("glTexSubImage2D", {k2D, 0, 0, 0, 32, 32, kRgba, kByte, g.buffer});
        const uint32_t corner = g.texture();   // a picture in the corner of a larger texture, as chips wanted it then
        g.filters();
        g.image(0, 64, 64, kRgba, kByte, {});
        { const auto brown = hero(48, 40); g.p.mem().copyIn(g.buffer, brown.data(), brown.size()); }
        g.gl("glTexSubImage2D", {k2D, 0, 0, 0, 48, 40, kRgba, kByte, g.buffer});
        g.gl("glBindTexture", {k2D, later});
        g.gl("glActiveTexture", {0x84C1});
        g.p.pictures().watch();
        g.gl("glBindTexture", {k2D, small});
        const int32_t unit = HostGL::hgGetInt(g.host(), 0x84E0), bound = HostGL::hgGetInt(g.host(), 0x8069);
        auto all = g.paused([&] { return g.p.pictures().look(); });
        const auto inCorner = std::ranges::find_if(all, [](const auto& one) { return one.width == 48; });
        const bool hasCorner = inCorner != all.end() && inCorner->height == 40 && inCorner->small.width == 48 && is(inCorner->small.rgba, 5, 200, 30, 20) && is(inCorner->small.rgba, 39 * 48 + 47, 10, 40, 220);
        const std::string cornerKey = hasCorner ? inCorner->key : "";
        check(hasCorner, "pictures: one that fills only a corner of its texture is found, without what lies around it");
        if (hasCorner) all.erase(inCorner);
        check(all.size() == 3 && all[0].width == 17 && all[0].onScreen && all[1].width == 64 && all[1].height == 32 && all[2].width == 32 && !all[2].onScreen,
              "pictures: the game's are found, those that it draws with come first, and neither letters nor films are among them");
        check(HostGL::hgGetInt(g.host(), 0x84E0) == unit && HostGL::hgGetInt(g.host(), 0x8069) == bound && !g.host()->fn.glGetError(), "pictures: the game's own bindings are as it left them, without an error");
        if (all.size() != 3) return;
        // Angry Birds draws with one picture, and never picks it anew.
        g.p.pictures().watch();
        g.p.pictures().framed(g.host());
        const auto held = g.paused([&] { return g.p.pictures().look(); });
        check(held.size() == 4 && held[0].width == 32 && held[0].onScreen && held[1].width == 17 && held[1].onScreen && !held[2].onScreen && HostGL::hgGetInt(g.host(), 0x84E0) == unit && !g.host()->fn.glGetError(),
              "pictures: and those that it already held, too");
        check(all[1].small.width == 64 && is(all[1].small.rgba, 5, 200, 30, 20) && is(all[1].small.rgba, 60, 10, 40, 220) && all[1].small.rgba[(20 * 64 + 60) * 4 + 3] == 90 && is(all[0].small.rgba, 100, 255, 255, 255),
              "pictures: and look as the game made them, with what is seen through");
        key = all[1].key;
        fs::create_directories(g.folder / (key + ".txt"));   // no room for all of it
        check(!g.paused([&] { return g.p.pictures().save(key); }) && !fs::exists(g.folder / (key + "-was.png")), "pictures: half of a picture isn't one that was saved");
        fs::remove(g.folder / (key + ".txt"));
        check(g.paused([&] { return g.p.pictures().save(key); }) && fs::exists(g.folder / (key + "-was.png")) && fs::exists(g.folder / (key + ".txt")), "pictures: one of them can be saved");
        write(g.folder / (key + ".png"), plain(10, 10, 0, 250, 250), 10, 10);
        check(g.paused([&] { return g.p.pictures().reload(); }) == 1, "pictures: the player's picture goes into the running game");
        check(is(g.shown(hero1, 64, 32), 700, 0, 250, 250) && is(g.shown(later, 32, 32), 9, 20, 160, 30), "pictures: in its size, and only there");
        if (hasCorner) {
            check(g.paused([&] { return g.p.pictures().save(cornerKey); }), "pictures: that one can be saved, too");
            write(g.folder / (cornerKey + ".png"), plain(10, 10, 250, 0, 250), 10, 10);
            const bool goesIn = g.paused([&] { return g.p.pictures().reload(); }) == 1;
            const auto now = g.shown(corner, 64, 64);
            check(goesIn && is(now, 0, 250, 0, 250) && is(now, 39 * 64 + 47, 250, 0, 250) && now[(39 * 64 + 50) * 4 + 3] == 0 && now[(42 * 64 + 5) * 4 + 3] == 0, "pictures: and the player's lies in the same corner");
            fs::remove(g.folder / (cornerKey + ".png"));
            const bool goesBack = g.paused([&] { return g.p.pictures().reload(); }) == 1;
            const auto then = g.shown(corner, 64, 64);
            check(goesBack && is(then, 5, 200, 30, 20) && is(then, 10 * 64 + 40, 10, 40, 220), "pictures: until it's put back");
        }
        const auto part = plain(4, 4, 9, 9, 9);
        g.p.mem().copyIn(g.buffer, part.data(), part.size());
        g.gl("glActiveTexture", {0x84C0});
        g.gl("glBindTexture", {k2D, hero1});
        g.gl("glTexSubImage2D", {k2D, 0, 0, 0, 4, 4, kRgba, kByte, g.buffer});
        check(is(g.shown(hero1, 64, 32), 0, 0, 250, 250), "pictures: the game doesn't draw over it");
        all = g.paused([&] { return g.p.pictures().look(); });
        check(all.size() == 4 && std::ranges::all_of(all, [&](const auto& one) { return one.swapped == (one.key == key); }), "pictures: it's known as a swapped one, and no other is");
        fs::remove(g.folder / (key + ".png"));
        check(g.paused([&] { return g.p.pictures().reload(); }) == 1 && is(g.shown(hero1, 64, 32), 5, 200, 30, 20), "pictures: without the player's file the game has its own again");
        write(g.folder / (key + ".png"), plain(128, 64, 250, 200, 0), 128, 64);
        (void)film;
    }
    {
        Game g(home, egl);   // the next start
        check(g.p.pictures().swaps() >= 2, "pictures: the next start knows the swap, for the smaller size too");
        const uint32_t name = g.texture();
        g.filters();
        g.image(0, 64, 32, kRgba, kByte, hero(64, 32));
        g.image(1, 32, 16, kRgba, kByte, hero(32, 16));
        check(is(g.shown(name, 64, 32), 40, 250, 200, 0), "pictures: and the game gets the player's as soon as it loads its own");
        g.gl("glTexParameteri", {k2D, 0x2801, 0x2701});   // it uses the smaller sizes as well
        const uint32_t less = g.texture();                 // little memory: only the smaller one
        g.filters();
        g.image(0, 32, 16, kRgba, kByte, hero(32, 16));
        check(is(g.shown(less, 32, 16), 40, 250, 200, 0), "pictures: also where it loads only the smaller size");
        const uint32_t other = g.texture();
        g.filters();
        g.image(0, 64, 32, kRgba, kByte, plain(64, 32, 1, 1, 1));
        check(is(g.shown(other, 64, 32), 40, 1, 1, 1), "pictures: another picture stays as it is");
        g.gl("glPixelStorei", {0x0CF5, 1});
        g.image(0, 64, 32, kRgba, kByte, hero(64, 32));
        check(HostGL::hgGetInt(g.host(), 0x0CF5) == 1 && !g.host()->fn.glGetError(), "pictures: what the game set for its uploads stays");

        const uint32_t small = g.texture();   // all sizes, down to one pixel
        g.filters();
        for (int level = 0; level < 7; ++level) g.image(level, std::max(1, 64 >> level), std::max(1, 32 >> level), kRgba, kByte, level ? plain(std::max(1, 64 >> level), std::max(1, 32 >> level), 9, 9, 9) : hero(64, 32));
        bool all = true;
        for (int level = 0; level < 7; ++level) all = all && is(g.shown(small, std::max(1, 64 >> level), std::max(1, 32 >> level), level), 0, 250, 200, 0);
        check(all, "pictures: the player's is in every size of it, also the smallest");
        const uint32_t made = g.texture();    // the chip makes the smaller sizes
        g.filters();
        g.gl("glTexParameteri", {k2D, 0x2801, 0x2701});
        g.image(0, 64, 32, kRgba, kByte, hero(64, 32));
        g.gl("glGenerateMipmap", {k2D});
        const std::string key = [&] { for (const auto& file : fs::directory_iterator(g.folder)) if (file.path().extension() == ".txt") if (fs::exists(fs::path(file.path()).replace_extension(".png"))) return file.path().stem().string(); return std::string(); }();
        write(g.folder / (key + ".png"), plain(64, 32, 0, 0, 250), 64, 32);
        g.paused([&] { return g.p.pictures().reload(); });
        check(is(g.shown(made, 64, 32), 40, 0, 0, 250) && is(g.shown(made, 16, 8, 2), 40, 0, 0, 250), "pictures: sizes that the chip made are made again");
        check(is(g.shown(small, 1, 1, 6), 0, 0, 0, 250) && is(g.shown(small, 2, 1, 5), 0, 0, 0, 250), "pictures: and the game's own small ones change along");

        // The app runs out of memory in the middle of it.
        const uint32_t group = g.host()->guestSharegroup;
        const int32_t bound = HostGL::hgGetInt(g.host(), 0x8069);
        bool thrown = false;
        try { HostGL::inOwnContext(g.p, group, [](HostGL::HostContext&) { throw std::bad_alloc(); }); } catch (const std::bad_alloc&) { thrown = true; }
        check(thrown && bound && HostGL::hgGetInt(g.host(), 0x8069) == bound, "pictures: whatever happens the game draws where it did");
        // The game makes everything anew: the same names, other textures.
        g.p.pictures().forget(group);
        g.gl("glBindTexture", {k2D, made});
        g.image(0, 64, 32, kRgba, kByte, hero(64, 32));
        check(is(g.shown(made, 64, 32), 40, 0, 0, 250), "pictures: a game that starts its drawing over gets the player's picture again");
    }
    fs::remove_all(home);
}

void effects(const Check& check, const std::shared_ptr<HostGL::Platform>& egl) {
    constexpr int w = 96, h = 160;
    std::vector<uint8_t> game(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const uint8_t c[] = {uint8_t(x * 2), uint8_t(y), uint8_t((x / 12 + y / 12) % 2 ? 200 : 40), 255};
        std::memcpy(&game[(size_t(y) * w + size_t(x)) * 4], c, 4);
    }
    const char* names[] = {"pixels", "film", "negative", "rainbow", "waves", "bubble", "mirror", "heat", "pocket", "dream"};
    bool known = screenEffectNamed("nothing") == ScreenEffect::None, changes = true, clear = true;
    for (int i = 0; i < 10; ++i) {
        known = known && screenEffectNamed(names[i]) == ScreenEffect(i + 1);
        auto fine = game;   // giant pixels are two by two here
        for (size_t k = 0; k < fine.size(); k += 4) if ((k / 4 + k / 4 / w) % 2) fine[k] = uint8_t(255 - fine[k]);
        auto out = fine;
        applyScreenEffect(out.data(), w, h, ScreenEffect(i + 1), 0.7f);
        size_t other = 0;
        for (size_t k = 0; k < out.size(); ++k) other += std::abs(out[k] - fine[k]) > 4;
        changes = changes && other > out.size() / 50;
        std::vector<uint8_t> nothing(size_t(w) * h * 4);
        applyScreenEffect(nothing.data(), w, h, ScreenEffect(i + 1), 0.7f);
        clear = clear && std::all_of(nothing.begin(), nothing.end(), [](uint8_t v) { return v == 0; });
    }
    check(known, "effects: each has its name");
    check(changes, "effects: each of them can be seen");
    check(clear, "effects: where nothing is drawn nothing appears");
    auto twice = game;
    applyScreenEffect(twice.data(), w, h, ScreenEffect::Negative, 0);
    applyScreenEffect(twice.data(), w, h, ScreenEffect::Negative, 0);
    check(twice == game, "effects: the negative of a negative is the picture");
    if (!egl) return;
    const fs::path home = fs::temp_directory_path() / ("hvm-effects-" + std::to_string(::getpid()));
    {
        Game g(home, egl);
        const auto& f = g.host()->fn;
        uint32_t fbo = 0, rb = 0;
        f.glGenFramebuffers(1, &fbo);
        f.glBindFramebuffer(0x8D40, fbo);
        f.glGenRenderbuffers(1, &rb);
        f.glBindRenderbuffer(0x8D41, rb);
        f.glRenderbufferStorage(0x8D41, 0x8058, w, h);
        f.glFramebufferRenderbuffer(0x8D40, 0x8CE0, 0x8D41, rb);
        double worst = 0;
        bool untouched = true;
        const char* least = "";
        for (int i = 0; i < 10; ++i) {
            // Put the picture into the buffer by way of a texture and the engine's own reader is not needed: a clear for each block is enough.
            f.glEnable(0x0C11);
            for (int y = 0; y < h; y += 4) for (int x = 0; x < w; x += 4) {
                const uint8_t* c = &game[(size_t(y) * w + size_t(x)) * 4];
                f.glScissor(x, y, 4, 4);
                f.glClearColor(float(c[0]) / 255, float(c[1]) / 255, float(c[2]) / 255, 1);
                f.glClear(0x4000);
            }
            f.glDisable(0x0C11);
            std::vector<uint8_t> before(game.size()), after(game.size());
            f.glReadPixels(0, 0, w, h, kRgba, kByte, before.data());
            g.p.effects().set(ScreenEffect(i + 1));
            const float t = g.p.effects().seconds();
            g.p.effects().draw(g.host(), rb, w, h);
            const float t2 = g.p.effects().seconds();
            untouched = untouched && uint32_t(HostGL::hgGetInt(g.host(), 0x8CA6)) == fbo && !f.glGetError();
            f.glReadPixels(0, 0, w, h, kRgba, kByte, after.data());
            applyScreenEffect(before.data(), w, h, ScreenEffect(i + 1), (t + t2) / 2);
            double off = 0;
            for (size_t k = 0; k < after.size(); ++k) off += std::abs(int(after[k]) - int(before[k]));
            off /= double(after.size());
            if (off > worst) { worst = off; least = names[i]; }
        }
        if (worst > 6) std::printf("    %s is %.1f off\n", least, worst);
        check(worst <= 6, "effects: the graphics chip's look the same as the processor's");
        check(untouched, "effects: the game's own bindings are as it left them, without an error");
        g.p.effects().set(ScreenEffect::None);
        std::vector<uint8_t> before(game.size()), after(game.size());
        f.glReadPixels(0, 0, w, h, kRgba, kByte, before.data());
        g.p.effects().draw(g.host(), rb, w, h);
        f.glReadPixels(0, 0, w, h, kRgba, kByte, after.data());
        check(before == after, "effects: without one the picture is the game's");
    }
    fs::remove_all(home);
}

// Corruption Mode (runtime/gl/Glitch.hpp): what is drawn goes wrong, and the game's own things don't.
void glitches(const Check& check, const std::shared_ptr<HostGL::Platform>& egl) {
    constexpr int w = 128, h = 128;
    const fs::path home = fs::temp_directory_path() / ("hvm-glitches-" + std::to_string(::getpid()));
    {
        auto cfg = Game::config(home, egl);
        cfg.corruption.enabled = true;
        cfg.corruption.intervalSeconds = 1000;
        cfg.corruption.seed = 0xAB3F;
        cfg.corruption.affectMemory = cfg.corruption.affectAudio = false;
        Game g(home, std::move(cfg), 1);
        if (!g.host()) { check(false, "glitches: the game has a context"); return; }
        const auto& f = g.host()->fn;
        uint32_t fbo = 0, rb = 0;
        f.glGenFramebuffers(1, &fbo);
        f.glBindFramebuffer(0x8D40, fbo);
        f.glGenRenderbuffers(1, &rb);
        f.glBindRenderbuffer(0x8D41, rb);
        f.glRenderbufferStorage(0x8D41, 0x8058, w, h);
        f.glFramebufferRenderbuffer(0x8D40, 0x8CE0, 0x8D41, rb);
        g.gl("glViewport", {0, 0, w, h});
        const uint32_t name = g.texture();
        g.filters();
        const auto drawn = hero(32, 32);
        g.image(0, 32, 32, kRgba, kByte, drawn);
        g.gl("glEnable", {k2D});
        g.gl("glEnableClientState", {0x8074});
        g.gl("glEnableClientState", {0x8078});
        // A level: 8 by 8 tiles, each with its own corners and its own place on the picture.
        std::vector<float> corners;
        for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
            const float l = float(x) / 4 - 1, b = float(y) / 4 - 1, r = l + 0.22f, t = b + 0.22f, u = float(x) / 8, v = float(y) / 8, d = 0.125f;
            for (const auto& [px, py, tx, ty] : {std::array{l, b, u, v}, {r, b, u + d, v}, {l, t, u, v + d}, {l, t, u, v + d}, {r, b, u + d, v}, {r, t, u + d, v + d}})
                corners.insert(corners.end(), {px, py, 0, tx, ty});
        }
        const uint32_t bytes = uint32_t(corners.size() * 4), memory = g.p.heap().alloc(bytes);
        g.p.mem().copyIn(memory, corners.data(), bytes);
        g.gl("glGenBuffers", {1, g.buffer});
        const uint32_t vbo = g.p.mem().read<uint32_t>(g.buffer);
        g.gl("glBindBuffer", {0x8892, vbo});
        g.gl("glBufferData", {0x8892, bytes, memory, 0x88E4});
        const auto picture = [&](bool inBuffer) {
            g.gl("glBindBuffer", {0x8892, inBuffer ? vbo : 0});
            const uint32_t at = inBuffer ? 0 : memory;
            f.glClearColor(0, 0, 0, 1);
            f.glClear(0x4000);
            g.gl("glVertexPointer", {3, 0x1406, 20, at});
            g.gl("glTexCoordPointer", {2, 0x1406, 20, at + 12});
            for (uint32_t row = 0; row < 8; ++row) g.gl("glDrawArrays", {4, row * 48, 48});
            std::vector<uint8_t> out(size_t(w) * h * 4);
            f.glReadPixels(0, 0, w, h, kRgba, kByte, out.data());
            g.p.corruptor().tick(g.p);
            return out;
        };
        const auto off = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
            size_t n = 0;
            for (size_t i = 0; i < a.size(); i += 4) n += std::memcmp(&a[i], &b[i], 4) != 0;
            return n;
        };
        for (int i = 0; i < 3; ++i) picture(true);
        const auto clean = picture(true), cleanToo = picture(false);
        size_t shows = 0;
        for (size_t i = 0; i < clean.size(); i += 4) shows += clean[i] || clean[i + 1] || clean[i + 2];
        check(shows > w * h / 2 && !off(clean, cleanToo) && !g.p.corruptor().activeCount(), "glitches: a game starts clean");
        std::vector<size_t> bad;
        for (int i = 0; i < 16; ++i) { g.p.corruptor().blastNow(g.p); bad.push_back(off(clean, picture(true))); }
        const auto broken = picture(true);
        check(bad.back() > 400, "glitches: after a while the picture is far from the game's");
        check(!off(broken, picture(true)), "glitches: what is broken stays broken the same way");
        check(off(clean, picture(false)) > 400, "glitches: also where a game draws from its own memory");
        std::vector<float> now(corners.size());
        g.p.mem().copyOut(now.data(), memory, bytes);
        check(now == corners && g.shown(name, 32, 32) == drawn && uint32_t(HostGL::hgGetInt(g.host(), 0x8069)) == name && !f.glGetError(),
              "glitches: the game's own corners, picture and bindings are as it left them, without an error");
        f.glBindFramebuffer(0x8D40, fbo);
        for (int i = 0; i < 16; ++i) g.p.corruptor().undo(g.p);
        check(!off(clean, picture(true)) && !off(clean, picture(false)), "glitches: with each of them undone the picture is the game's again");
        for (int i = 0; i < 6; ++i) g.p.corruptor().blastNow(g.p);
        picture(true);
        g.gl("glBindBuffer", {0x8892, vbo});
        g.gl("glBufferSubData", {0x8892, 0, bytes, memory});   // the game fills its buffer again while it is broken
        picture(true);
        g.p.corruptor().clear(g.p);
        check(!off(clean, picture(true)), "glitches: Clear brings all of it back");
    }
    fs::remove_all(home);
}

void sounds(const Check& check) {
    using Audio::SoundEffect;
    constexpr float kRate = 44100;
    // How high a tone is: how often it goes from below to above zero in a second.
    const auto played = [&](SoundEffect& effect, float hertz, float& loud) {
        std::vector<float> l(44100), r;
        for (size_t i = 0; i < l.size(); ++i) l[i] = 0.5f * std::sin(float(i) * 2 * 3.14159265f * hertz / kRate);
        r = l;
        for (size_t i = 0; i < l.size(); i += 441) effect.process(&l[i], &r[i], 441, kRate);
        int turns = 0;
        double sum = 0;
        for (size_t i = 22050; i < l.size(); ++i) { turns += l[i - 1] < 0 && l[i] >= 0; sum += double(l[i]) * double(l[i]); }
        loud = float(std::sqrt(sum / 22050));
        return float(turns) * 2;
    };
    float loud = 0;
    SoundEffect none;
    std::vector<float> a{0.1f, -0.2f, 0.3f}, b = a, was = a;
    none.process(a.data(), b.data(), 3, kRate);
    check(a == was && b == was, "sounds: without an effect nothing changes");
    SoundEffect one;
    one.set(SoundEffect::named("squeaky"));
    const float high = played(one, 440, loud);
    check(high > 440 * 1.45f && high < 440 * 1.95f && loud > 0.2f && loud < 0.45f, "sounds: squeaky is higher, and as loud");
    one.set(SoundEffect::named("deep"));
    const float deep = played(one, 440, loud);
    check(deep > 440 * 0.5f && deep < 440 * 0.75f && loud > 0.2f, "sounds: deep is lower");
    one.set(SoundEffect::named("telephone"));
    float bass = 0, voice = 0;
    played(one, 60, bass); played(one, 1200, voice);
    check(voice > bass * 3, "sounds: a telephone has no bass");
    one.set(SoundEffect::named("robot"));
    played(one, 440, loud);
    check(loud > 0.15f && loud < 0.6f, "sounds: a robot is heard");
    one.set(SoundEffect::None);
    std::vector<float> l{0.25f}, r{0.5f};
    one.process(l.data(), r.data(), 1, kRate);
    check(l[0] == 0.25f && r[0] == 0.5f, "sounds: and afterwards the game sounds as it did");
}

} // namespace

int runPlayEffectTests(const std::function<void(bool, const char*)>& check) {
    std::string why;
    const auto egl = HostGL::createEglPlatform(&why);
    if (!egl) std::printf("    no OpenGL here (%s): pictures aren't caught\n", why.c_str());
    if (egl) { pictures(check, egl); glitches(check, egl); }
    effects(check, egl);
    sounds(check);
    return 0;
}
