// The picture that goes with a backup: what the graphics chip drew, the UIKit layer over it, turned the way the game is
// held (runtime/gl/Picture.hpp), and the copy of one frame that a directly presented game leaves behind (HostGL.hpp).
#include "runtime/gl/HostGL.hpp"
#include "runtime/uikit/UIKit.hpp"
#include "runtime/Process.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;

namespace {

using Check = std::function<void(bool, const char*)>;
struct Color { int r = 0, g = 0, b = 0, a = 255; };
constexpr Color kRed{200, 0, 0}, kGreen{0, 200, 0}, kBlue{0, 0, 200}, kWhite{200, 200, 200}, kClear{0, 0, 0, 0};

void set(Pixels& p, int x, int y, Color c) {
    uint8_t* at = p.rgba.data() + size_t((p.bottomUp ? p.height - 1 - y : y) * p.width + x) * 4;
    at[0] = uint8_t(c.r); at[1] = uint8_t(c.g); at[2] = uint8_t(c.b); at[3] = uint8_t(c.a);
}
Pixels blank(int w, int h, Color c, bool bottomUp = false) {
    Pixels p{w, h, std::vector<uint8_t>(size_t(w) * size_t(h) * 4), bottomUp};
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) set(p, x, y, c);
    return p;
}
// Red top left, green top right, blue bottom left, white bottom right, as someone looking at it sees them.
Pixels corners(int w, int h, bool bottomUp = false) {
    Pixels p = blank(w, h, kRed, bottomUp);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) set(p, x, y, y < h / 2 ? (x < w / 2 ? kRed : kGreen) : (x < w / 2 ? kBlue : kWhite));
    return p;
}
// The colours in the middle of the four quarters: "RGBW" is `corners` upright.
std::string quarters(const Pixels& p) {
    std::string s;
    if (p.empty()) return "nothing";
    for (int i = 0; i < 4; ++i) {
        const int x = (i % 2 ? 3 : 1) * p.width / 4, y = (i / 2 ? 3 : 1) * p.height / 4;
        const uint8_t* c = p.rgba.data() + size_t(y * p.width + x) * 4;
        const bool r = c[0] > 100, g = c[1] > 100, b = c[2] > 100;
        s += r && g && b ? 'W' : r && !g && !b ? 'R' : g && !r && !b ? 'G' : b && !r && !g ? 'B' : !r && !g && !b ? '.' : '?';
    }
    return s;
}
std::string size(const Pixels& p) { return std::to_string(p.width) + "x" + std::to_string(p.height); }

void composition(const Check& check) {
    const float whole[6] = {1 / 320.f, 0, 0, 1 / 480.f, 0, 0};
    const Pixels none;

    Pixels out = stillPicture(corners(320, 480, true), whole, none, 320, 480, 1, 240);
    check(quarters(out) == "RGBW" && size(out) == "160x240" && !out.bottomUp && out.rgba[3] == 255,
          "a portrait game's picture is upright and as large as asked");
    out = stillPicture(corners(320, 480, true), whole, none, 320, 480, 2, 240);
    check(quarters(out) == "WBGR" && size(out) == "160x240", "a game held upside down is turned round");
    // Landscape, on a portrait screen: home button on the right (3) and on the left (4).
    out = stillPicture(corners(320, 480, true), whole, none, 320, 480, 3, 240);
    check(quarters(out) == "GWRB" && size(out) == "240x160", "a landscape picture is wide, and turned for a home button on the right");
    out = stillPicture(corners(320, 480, true), whole, none, 320, 480, 4, 240);
    check(quarters(out) == "BRWG" && size(out) == "240x160", "and for a home button on the left");

    // A landscape game draws a 480x320 frame that UIKit lays out turned on the portrait screen: the picture is that frame.
    // The layer's point (x, y) of 480x320 goes to (320 - y, x) for a home button on the right.
    const float turned[6] = {0, 1 / 480.f, -1 / 320.f, 0, 1, 0};
    out = stillPicture(corners(480, 320, true), turned, none, 320, 480, 3, 240);
    check(quarters(out) == "RGBW" && size(out) == "240x160", "a landscape game's own frame comes out upright");
    const float other[6] = {0, -1 / 480.f, 1 / 320.f, 0, 0, 1};
    out = stillPicture(corners(480, 320, true), other, none, 320, 480, 4, 240);
    check(quarters(out) == "RGBW", "also with the home button on the left");

    // A frame that covers only the lower half of the screen.
    const float half[6] = {1 / 320.f, 0, 0, 0.5f / 240.f, 0, 0.5f};
    out = stillPicture(blank(320, 240, kWhite, true), half, none, 320, 480, 1, 240);
    check(quarters(out) == "..WW", "a frame stays in its place on the screen, and the rest is black");

    // The UIKit layer: solid in one corner, see-through elsewhere, half see-through in another.
    Pixels over = blank(32, 48, kClear);
    for (int y = 0; y < 24; ++y) for (int x = 0; x < 16; ++x) set(over, x, y, kGreen);
    for (int y = 24; y < 48; ++y) for (int x = 16; x < 32; ++x) set(over, x, y, {100, 0, 0, 128});
    out = stillPicture(corners(320, 480, true), whole, over, 320, 480, 1, 240);
    check(quarters(out).substr(0, 3) == "GGB", "buttons over the game are in the picture, and the game shows where there are none");
    {
        const uint8_t* c = out.rgba.data() + size_t(180 * out.width + 120) * 4;
        check(c[0] > 190 && c[0] < 205 && c[1] > 90 && c[1] < 105 && c[2] > 90 && c[2] < 105, "a half see-through layer is mixed with the game");
    }
    out = stillPicture(none, whole, corners(32, 48), 320, 480, 1, 240);
    check(quarters(out) == "RGBW" && size(out) == "32x48", "a game drawn by UIKit alone has a picture too, never larger than it was");

    check(stillPicture(blank(320, 480, kBlue, true), whole, none, 320, 480, 1, 240).empty(), "one colour all over is no picture");
    check(!stillPicture(corners(320, 480, true), whole, none, 320, 480, 1, 240).empty() &&
          stillPicture(none, whole, none, 320, 480, 1, 240).empty(), "nothing drawn: no picture");
    const float nowhere[6] = {};
    check(stillPicture(corners(320, 480, true), nowhere, none, 320, 480, 1, 240).empty() &&
          stillPicture(corners(320, 480, true), whole, none, 0, 480, 1, 240).empty(), "a layer without a size, or a screen without one, is no picture");
    Pixels cut = corners(320, 480, true);
    cut.rgba.resize(100);
    check(stillPicture(cut, whole, none, 320, 480, 1, 240).empty(), "a frame with less in it than its size says is left alone");

    // Small text and thin lines stay grey instead of vanishing: every second row white.
    Pixels lines = blank(320, 480, {0, 0, 0});
    for (int y = 0; y < 480; y += 2) for (int x = 0; x < 160; ++x) set(lines, x, y, kWhite);
    out = stillPicture(lines, whole, none, 320, 480, 1, 240);
    bool grey = true;
    for (int y = 10; y < 230; ++y) {
        const int v = out.rgba[size_t(y * out.width + 40) * 4];
        grey = grey && v > 60 && v < 140;
    }
    check(grey, "thin lines are averaged, not dropped");
}

// A graphics chip that has one colour in its drawable.
struct ShowingGL final : HostGL::Platform {
    static std::map<uint32_t, int32_t>& state() { static std::map<uint32_t, int32_t> s; return s; }
    static int& reads() { static int n = 0; return n; }
    // How the game packs what it reads: row length, rows and pixels to skip, and the buffer it reads into. An ES 2 chip
    // knows none of them, nor a framebuffer that is only read from (although it hands out glBlitFramebuffer, as EGL
    // allows): asking is an error that leaves the answer alone, and so is setting them.
    static constexpr uint32_t kRowLength = 0x0D02, kSkipRows = 0x0D03, kSkipPixels = 0x0D04, kIntoBuffer = 0x88ED;
    static bool& es3() { static bool b = true; return b; }
    static uint32_t& error() { static uint32_t e = 0; return e; }
    static int& strays() { static int n = 0; return n; }   // reads for the app that these settings would send elsewhere
    static bool& refuses() { static bool b = false; return b; }   // the framebuffer can't be read
    static bool packs(uint32_t name) { return name == kRowLength || name == kSkipRows || name == kSkipPixels || name == kIntoBuffer; }
    static void getIntegerv(uint32_t name, int32_t* out) {
        if ((packs(name) || name == 0x8CAA) && !es3()) { error() = 0x0500; return; }
        *out = name == 0x8CA7 ? 1 : name == 0x8CA6 ? state()[0x8D40] : name == 0x8CAA ? state()[0x8D40] :
               name == 0x0D05 ? (state().count(name) ? state()[name] : 4) : packs(name) ? state()[name] : 0;
    }
    static void attachment(uint32_t, uint32_t, uint32_t what, int32_t* out) { *out = what == 0x8CD0 ? 0x8D41 : 1; }
    static void bindBuffer(uint32_t target, uint32_t buffer) { if (target == 0x88EB) state()[kIntoBuffer] = int32_t(buffer); }
    static void gen(int32_t n, uint32_t* out) { for (int i = 0; i < n; ++i) out[i] = 77; }
    static void bind(uint32_t target, uint32_t fb) { state()[target] = int32_t(fb); }
    static void attach(uint32_t, uint32_t, uint32_t, uint32_t rb) { state()[1] = int32_t(rb); }
    static void pixelStore(uint32_t name, int32_t value) {
        if (packs(name) && !es3()) { error() = 0x0500; return; }
        state()[name] = value;
    }
    static void blit(int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t) {}
    static uint32_t getError() { return std::exchange(error(), 0u); }
    static void readPixels(int32_t, int32_t, int32_t w, int32_t h, uint32_t, uint32_t, void* out) {
        if (w > 1) ++reads();
        if (refuses()) { error() = 0x0506; return; }
        if (state()[kRowLength] || state()[kSkipRows] || state()[kSkipPixels] || state()[kIntoBuffer]) { ++strays(); return; }
        for (int32_t i = 0; i < w * h; ++i) {
            const uint8_t px[4] = {uint8_t(i % 251), 7, uint8_t(state()[0x8D40]), 255};
            std::memcpy(static_cast<uint8_t*>(out) + i * 4, px, 4);
        }
    }
    const char* name() const override { return "picture-test"; }
    void* createContext(int, void*, bool& desktop) override { desktop = false; return new uint8_t(1); }
    void destroyContext(void* p) override { delete static_cast<uint8_t*>(p); }
    bool makeCurrent(void*) override { return true; }
    void* proc(void*, const char* n) override {
        const std::string s = n;
        if (s == "glGetIntegerv") return reinterpret_cast<void*>(&getIntegerv);
        if (s == "glGenFramebuffers") return reinterpret_cast<void*>(&gen);
        if (s == "glBindFramebuffer") return reinterpret_cast<void*>(&bind);
        if (s == "glFramebufferRenderbuffer") return reinterpret_cast<void*>(&attach);
        if (s == "glPixelStorei") return reinterpret_cast<void*>(&pixelStore);
        if (s == "glReadPixels") return reinterpret_cast<void*>(&readPixels);
        if (s == "glBindBuffer") return reinterpret_cast<void*>(&bindBuffer);
        if (s == "glGetFramebufferAttachmentParameteriv") return reinterpret_cast<void*>(&attachment);
        if (s == "glBlitFramebuffer") return reinterpret_cast<void*>(&blit);
        if (s == "glGetError") return reinterpret_cast<void*>(&getError);
        return nullptr;
    }
    bool drawableStorage(void*, uint32_t, int, int, bool& handled) override { handled = true; return true; }
    bool presentDirect(void*, uint32_t) override { return true; }
};

void keptFrames(const Check& check) {
    ProcessConfig cfg;
    cfg.homePath = (std::filesystem::temp_directory_path() / "hvm-picture-home").string();
    cfg.hostGL = std::make_shared<ShowingGL>();
    cfg.log = [](LogLevel, const std::string&) {};
    Process p(cfg);
    auto& r = ObjC::rt(p);
    auto& cpu = p.mainThread().cpu;
    const ObjC::Class cls = r.getClass("EAGLContext");
    const ObjC::id ctx = ObjC::id(r.send(cpu, ObjC::id(r.send(cpu, ObjC::id(cls), r.selAlloc)), "initWithAPI:", {2}));
    r.send(cpu, ObjC::id(cls), "setCurrentContext:", {ctx});
    const uint32_t layer = 0x4242;
    HostGL::renderbufferStorageFromDrawable(p, ctx, layer, 48, 32);
    auto present = [&] {
        uint32_t lay = 0; int w = 0, h = 0; std::vector<uint8_t> rgba; bool direct = false;
        return HostGL::presentRenderbuffer(p, ctx, lay, w, h, rgba, direct) && direct && rgba.empty();
    };
    Pixels frame;
    float unit[6] = {};
    ShowingGL::state()[0x8D40] = 5;   // the framebuffer the game has bound
    ShowingGL::reads() = 0;
    bool shown = present() && present();
    check(shown && ShowingGL::reads() == 0 && !HostGL::takeKeptFrame(p, frame, unit), "frames aren't copied until someone asks: copying costs time");

    HostGL::keepNextFrame(p);
    check(!HostGL::takeKeptFrame(p, frame, unit), "a frame that was asked for is there once the game shows one");
    shown = present() && present() && present();
    check(shown && ShowingGL::reads() == 1, "exactly one frame is copied, and the game still shows all of them itself");
    check(ShowingGL::state()[0x8D40] == 5 && ShowingGL::state()[1] == 1, "the copy is of the drawable, and the game's framebuffer is bound again");
    const bool got = HostGL::takeKeptFrame(p, frame, unit);
    check(got && frame.width == 48 && frame.height == 32 && frame.bottomUp && !frame.empty() && frame.rgba[4] == 1 && frame.rgba[6] == 77,
          "the copy has the drawable's size, lowest row first");
    check(std::abs(unit[0] - 1 / 48.f) < 1e-6f && std::abs(unit[3] - 1 / 32.f) < 1e-6f && unit[1] == 0 && unit[4] == 0,
          "a layer that UIKit hasn't placed fills the screen");
    check(!HostGL::takeKeptFrame(p, frame, unit), "a copy is given away once");

    HostGL::keepNextFrame(p);
    shown = present();
    HostGL::keepNextFrame(p);
    check(shown && !HostGL::takeKeptFrame(p, frame, unit), "a copy that nobody came for is not taken for the one asked for later");
    shown = present();
    check(shown && HostGL::takeKeptFrame(p, frame, unit), "that one comes with the next frame");

    const float turned[6] = {0, -2, 2, 0, 0, 96};
    HostGL::layerPlaced(p, layer, turned, 0, 0, 48, 32, 64, 96);
    HostGL::keepNextFrame(p);
    shown = present();
    const bool placed = HostGL::takeKeptFrame(p, frame, unit);
    check(shown && placed && unit[0] == 0 && std::abs(unit[1] + 2 / 96.f) < 1e-6f && std::abs(unit[2] - 2 / 64.f) < 1e-6f && unit[5] == 1,
          "with its place on the screen, once there is one");

    // A game may have left its own settings for reading pixels on: rows longer than the picture, some of them skipped,
    // all of it into a buffer object. Our copy has exactly the picture's size, so it is read without them.
    const std::map<uint32_t, int32_t> games = {{0x0D05, 1}, {ShowingGL::kRowLength, 96}, {ShowingGL::kSkipRows, 3},
                                               {ShowingGL::kSkipPixels, 5}, {ShowingGL::kIntoBuffer, 9}};
    auto kept = [&] {
        for (const auto& [name, value] : games) if (ShowingGL::state()[name] != value) return false;
        return true;
    };
    for (const auto& [name, value] : games) ShowingGL::state()[name] = value;
    ShowingGL::strays() = 0;
    HostGL::keepNextFrame(p);
    shown = present();
    check(shown && HostGL::takeKeptFrame(p, frame, unit) && ShowingGL::strays() == 0 && frame.rgba[4] == 1,
          "a game's own settings for reading pixels don't send the copy past its end");
    check(kept(), "and the game finds them as it left them");
    for (const auto& [name, value] : games) ShowingGL::state().erase(name);
    ShowingGL::es3() = false;
    HostGL::keepNextFrame(p);
    shown = present();
    check(shown && HostGL::takeKeptFrame(p, frame, unit) && frame.rgba[4] == 1 && p.callGuest(cpu, *p.lookupSymbol("_glGetError"), {}) == 0,
          "a chip that doesn't know these settings is no trouble, and the game hears of no error");
    ShowingGL::es3() = true;
    r.send(cpu, ObjC::id(cls), "setCurrentContext:", {0});
}

// Higher resolution: the game reads its own 48x32 picture out of a drawable that is stored at 96x64.
void gamesOwnReads(const Check& check) {
    ProcessConfig cfg;
    cfg.homePath = (std::filesystem::temp_directory_path() / "hvm-picture-home").string();
    cfg.hostGL = std::make_shared<ShowingGL>();
    cfg.resolutionScale = 2;
    cfg.log = [](LogLevel, const std::string&) {};
    Process p(cfg);
    auto& r = ObjC::rt(p);
    auto& cpu = p.mainThread().cpu;
    cpu.r[13] = p.heap().allocZeroed(65536) + 65536 - 16;   // room for the calls' arguments
    const ObjC::Class cls = r.getClass("EAGLContext");
    const ObjC::id ctx = ObjC::id(r.send(cpu, ObjC::id(r.send(cpu, ObjC::id(cls), r.selAlloc)), "initWithAPI:", {2}));
    r.send(cpu, ObjC::id(cls), "setCurrentContext:", {ctx});
    ShowingGL::state().clear();
    ShowingGL::state()[0x8D40] = 5;
    HostGL::renderbufferStorageFromDrawable(p, ctx, 0x4242, 48, 32);
    const uint32_t size = 64 * 40 * 4, at = p.heap().alloc(size);
    auto read = [&](uint32_t w, uint32_t h) {
        for (uint32_t i = 0; i < size; ++i) p.mem().write<uint8_t>(at + i, 0xEE);
        ShowingGL::reads() = ShowingGL::strays() = 0;
        p.callGuest(cpu, *p.lookupSymbol("_glReadPixels"), {0, 0, w, h, 0x1908, 0x1401, at});
    };
    auto byte = [&](uint32_t i) { return int(p.mem().read<uint8_t>(at + i)); };
    read(4, 2);
    // Row y of the larger picture is 8 wide, so its pixel x is number 8y + x: the first four give (0 + 1 + 8 + 9) / 4 = 4.
    check(ShowingGL::reads() == 1 && byte(0) == 4 && byte(4) == 6 && byte(16) == 20 && byte(1) == 7 && byte(32) == 0xEE,
          "a game that reads a picture drawn larger gets its own size back, averaged");
    ShowingGL::state()[ShowingGL::kRowLength] = 6;
    ShowingGL::state()[ShowingGL::kSkipRows] = 1;
    ShowingGL::state()[ShowingGL::kSkipPixels] = 2;
    read(4, 2);
    const uint32_t first = (1 * 6 + 2) * 4, second = first + 6 * 4;
    check(ShowingGL::strays() == 0 && byte(first) == 4 && byte(first + 4) == 6 && byte(second) == 20,
          "with rows of the length it asked for, at the place it asked for");
    check(byte(0) == 0xEE && byte(first - 1) == 0xEE && byte(first + 16) == 0xEE && byte(second - 1) == 0xEE && byte(second + 16) == 0xEE,
          "and what lies between its rows is left alone");
    check(ShowingGL::state()[ShowingGL::kRowLength] == 6 && ShowingGL::state()[ShowingGL::kSkipRows] == 1 &&
          ShowingGL::state()[ShowingGL::kSkipPixels] == 2, "its settings are as before");
    r.send(cpu, ObjC::id(cls), "setCurrentContext:", {0});
}

// What our own reads do wrong on an older chip is not the game's business; what the game did wrong is.
void errorsStayApart(const Check& check) {
    ProcessConfig cfg;
    cfg.homePath = (std::filesystem::temp_directory_path() / "hvm-picture-home").string();
    cfg.hostGL = std::make_shared<ShowingGL>();
    cfg.resolutionScale = 2;
    cfg.log = [](LogLevel, const std::string&) {};
    Process p(cfg);
    auto& r = ObjC::rt(p);
    auto& cpu = p.mainThread().cpu;
    cpu.r[13] = p.heap().allocZeroed(65536) + 65536 - 16;
    const ObjC::Class cls = r.getClass("EAGLContext");
    const ObjC::id ctx = ObjC::id(r.send(cpu, ObjC::id(r.send(cpu, ObjC::id(cls), r.selAlloc)), "initWithAPI:", {2}));
    r.send(cpu, ObjC::id(cls), "setCurrentContext:", {ctx});
    ShowingGL::state().clear();
    ShowingGL::state()[0x8D40] = 5;
    HostGL::renderbufferStorageFromDrawable(p, ctx, 0x4242, 48, 32);
    ShowingGL::es3() = false;
    ShowingGL::error() = 0;
    const uint32_t at = p.heap().alloc(48 * 32 * 4);
    auto present = [&] {
        uint32_t lay = 0; int w = 0, h = 0; std::vector<uint8_t> rgba; bool direct = false;
        return HostGL::presentRenderbuffer(p, ctx, lay, w, h, rgba, direct);
    };
    auto read = [&] { p.callGuest(cpu, *p.lookupSymbol("_glReadPixels"), {0, 0, 4, 2, 0x1908, 0x1401, at}); };
    auto heard = [&] { return uint32_t(p.callGuest(cpu, *p.lookupSymbol("_glGetError"), {})); };

    bool shown = present();   // the first frame is looked at for the report
    check(shown && heard() == 0, "a look at the first frame on an older chip leaves the game no error");
    HostGL::keepNextFrame(p);
    shown = present();
    Pixels frame;
    float unit[6] = {};
    check(shown && HostGL::takeKeptFrame(p, frame, unit) && heard() == 0, "nor does a copy of one");
    HostGL::keepNextFrame(p);
    ShowingGL::error() = 0x0501;
    shown = present();
    const uint32_t first = heard();
    check(shown && first == 0x0501 && heard() == 0, "an error of the game's own from before is still there for it, once");
    read();
    check(heard() == 0, "a game that reads a larger picture hears nothing of our questions");
    ShowingGL::refuses() = true;
    read();
    const uint32_t refused = heard();
    check(refused == 0x0506 && heard() == 0, "but it does hear that its read failed");
    ShowingGL::refuses() = false;
    ShowingGL::es3() = true;
    r.send(cpu, ObjC::id(cls), "setCurrentContext:", {0});
}

} // namespace

int runPictureTests(const std::function<void(bool, const char*)>& check) {
    composition(check);
    keptFrames(check);
    gamesOwnReads(check);
    errorsStayApart(check);
    return 0;
}
