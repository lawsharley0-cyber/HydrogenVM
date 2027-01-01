// "Higher resolution": the game draws the same as ever, and its picture is k times as large. A graphics chip that keeps what
// it is told says whether everything around the picture grew along.
#include "runtime/Process.hpp"
#include "runtime/gl/Finish.hpp"
#include "runtime/gl/HostGL.hpp"
#include "runtime/objc/ObjC.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;

namespace {

using Check = std::function<void(bool, const char*)>;
using Size = std::pair<int32_t, int32_t>;
using Area = std::array<int32_t, 4>;

struct Chip {
    struct Fbo { uint32_t type = 0, name = 0; };   // the colour part
    int32_t rb = 0, fbo = 0, readFbo = 0, tex = 0;
    int32_t colours = 1;               // glColorMask
    Area viewport{}, viewportOfCopy{};
    std::map<int32_t, Fbo> fbos;
    std::map<int32_t, Size> buffers, textures;
    std::map<int32_t, int32_t> samples;   // of a buffer, for each pixel
    uint32_t made = 100;               // the last name that was given out
    bool cuts = false;                 // glScissor counts
    int refused = 0, cut = 0;          // copies that a chip can't do, and ones that lost a part
    bool fails = false;                // nothing works: the runtime's own calls say 0x0505, and the game's copy 0x0506
    uint32_t error = 0;                // the first one that nobody has asked for yet
    Area between{};                    // what went into a picture of the runtime's own
    Area copied{};                     // the last copy inside of the chip: from, and how large
    Size copiedTo{-1, -1};
    int inPicture = 0, elsewhere = 0;  // draw calls since the last present, to the screen's buffer and to a texture
    std::vector<uint8_t> handed;       // the last pixels that came from outside
    Size handedSize{-1, -1}, handedTo{-1, -1};
};
Chip chip;

void getIntegerv(uint32_t what, int32_t* out) {
    switch (what) {
        case 0x8CA7: *out = chip.rb; break;
        case 0x8CA6: *out = chip.fbo; break;
        case 0x8CAA: *out = chip.readFbo; break;
        case 0x8069: *out = chip.tex; break;
        case 0x0C23: for (int i = 0; i < 4; ++i) out[i] = chip.colours; break;
        case 0x0BA2: for (int i = 0; i < 4; ++i) out[i] = chip.viewport[size_t(i)]; break;
        case 0x0D05: case 0x0CF5: *out = 4; break;   // the rows' alignment
        default: *out = 0;
    }
}
void bindRenderbuffer(uint32_t, uint32_t n) { chip.rb = int32_t(n); }
void bindFramebuffer(uint32_t target, uint32_t n) { if (target != 0x8CA8) chip.fbo = int32_t(n); if (target != 0x8CA9) chip.readFbo = int32_t(n); }
void bindTexture(uint32_t, uint32_t n) { chip.tex = int32_t(n); }
void deleteFramebuffers(int32_t n, const uint32_t* names) {
    for (int32_t i = 0; i < n; ++i) { chip.fbos.erase(int32_t(names[i])); if (chip.fbo == int32_t(names[i])) chip.fbo = 0; }
}
void framebufferRenderbuffer(uint32_t, uint32_t where, uint32_t, uint32_t n) { if (where == 0x8CE0) chip.fbos[chip.fbo] = {0x8D41, n}; }
void framebufferTexture2D(uint32_t, uint32_t where, uint32_t, uint32_t n, int32_t) { if (where == 0x8CE0) chip.fbos[chip.fbo] = {0x1702, n}; }
void attachment(uint32_t target, uint32_t where, uint32_t what, int32_t* out) {
    const Chip::Fbo a = where == 0x8CE0 ? chip.fbos[target == 0x8CA8 ? chip.readFbo : chip.fbo] : Chip::Fbo{};
    *out = int32_t(what == 0x8CD0 ? a.type : what == 0x8CD1 ? a.name : 0);
}
void bufferParameter(uint32_t, uint32_t what, int32_t* out) {
    *out = what == 0x8D42 ? chip.buffers[chip.rb].first : what == 0x8D43 ? chip.buffers[chip.rb].second : what == 0x8CAB ? chip.samples[chip.rb] : what == 0x8D44 ? 0x8058 : 0;
}
void wrong(uint32_t what) { if (chip.fails && !chip.error) chip.error = what; }
void renderbufferStorage(uint32_t, uint32_t, int32_t w, int32_t h) { if (chip.rb > 100) wrong(0x0505); chip.buffers[chip.rb] = {w, h}; chip.samples[chip.rb] = 0; }
void renderbufferStorageMultisample(uint32_t, int32_t samples, uint32_t, int32_t w, int32_t h) { chip.buffers[chip.rb] = {w, h}; chip.samples[chip.rb] = samples; }
void makeNames(int32_t n, uint32_t* out) { while (n-- > 0) *out++ = ++chip.made; }
void deleteRenderbuffers(int32_t n, const uint32_t* names) { while (n-- > 0) chip.buffers.erase(int32_t(names[n])); }
uint8_t isEnabled(uint32_t what) { return what == 0x0C11 && chip.cuts; }
void enable(uint32_t what) { if (what == 0x0C11) chip.cuts = true; }
void disable(uint32_t what) { if (what == 0x0C11) chip.cuts = false; }
void drawArrays(uint32_t, int32_t, int32_t) { ++(chip.fbos[chip.fbo].type == 0x8D41 ? chip.inPicture : chip.elsewhere); }
void drawFromBase(uint32_t mode, uint32_t, uint32_t, int32_t count, uint32_t, const void*, int32_t) { drawArrays(mode, 0, count); }
void clear(uint32_t) {}
void colorMask(uint8_t r, uint8_t, uint8_t, uint8_t) { chip.colours = r; }
void viewport(int32_t x, int32_t y, int32_t w, int32_t h) { chip.viewport = {x, y, w, h}; }
void pixelStorei(uint32_t, int32_t) {}
uint32_t getError() { return std::exchange(chip.error, 0u); }
int channels(uint32_t format) { return format == 0x1908 ? 4 : format == 0x1907 ? 3 : format == 0x190A ? 2 : 1; }
void hand(int32_t w, int32_t h, uint32_t format, const void* p) {
    chip.handedSize = p ? Size{w, h} : Size{-1, -1};
    chip.handed.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + (p ? size_t(w) * size_t(h) * size_t(channels(format)) : 0));
}
void texImage2D(uint32_t, int32_t, int32_t, int32_t w, int32_t h, int32_t, uint32_t format, uint32_t, const void* p) { chip.textures[chip.tex] = {w, h}; hand(w, h, format, p); }
void texSubImage2D(uint32_t, int32_t, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t format, uint32_t, const void* p) { hand(w, h, format, p); chip.handedTo = {x, y}; }
void copyTexImage2D(uint32_t, int32_t, uint32_t, int32_t x, int32_t y, int32_t w, int32_t h, int32_t) { chip.copied = {x, y, w, h}; chip.copiedTo = {0, 0}; chip.textures[chip.tex] = {w, h}; }
void copyTexSubImage2D(uint32_t, int32_t, int32_t toX, int32_t toY, int32_t x, int32_t y, int32_t w, int32_t h) { chip.copied = {x, y, w, h}; chip.copiedTo = {toX, toY}; }
void blitFramebuffer(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t tx0, int32_t ty0, int32_t tx1, int32_t ty1, uint32_t, uint32_t) {
    const Chip::Fbo read = chip.fbos[chip.readFbo], drawn = chip.fbos[chip.fbo];
    if (read.type == 0x8D41 && chip.samples[int32_t(read.name)] > 0 && Area{x0, y0, x1, y1} != Area{tx0, ty0, tx1, ty1}) { ++chip.refused; return; }
    if (drawn.type == 0x8D41 && drawn.name > 100) {   // one that the runtime made for itself: all of it is needed
        if (chip.cuts || chip.buffers[int32_t(drawn.name)] != chip.buffers[int32_t(read.name)]) ++chip.cut;
        chip.between = {x0, y0, x1 - x0, y1 - y0};
        return;
    }
    wrong(0x0506);
    chip.copied = {x0, y0, x1 - x0, y1 - y0};
    chip.viewportOfCopy = {tx0, ty0, tx1 - tx0, ty1 - ty0};
}
// Each of the game's pixels is three by three here: two of them are 9 brighter, and all 9 together come to the game's own colour.
void readPixels(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t, uint32_t, void* out) {
    auto* p = static_cast<uint8_t*>(out);
    for (int32_t yy = y; yy < y + h; ++yy)
        for (int32_t xx = x; xx < x + w; ++xx) {
            const int extra = yy % 3 == 1 && xx % 3 != 1 ? 9 : 0;
            *p++ = uint8_t(xx / 3 + extra); *p++ = uint8_t(yy / 3 + extra); *p++ = 100; *p++ = 255;
        }
}

struct Screen final : HostGL::Platform {
    std::vector<Size> made;
    int contexts = 0, shown = 0;
    std::vector<int> drawnFor;         // draw calls in each picture that was shown
    const char* name() const override { return "larger-picture-test"; }
    void* createContext(int, void*, bool& desktop) override { desktop = false; ++contexts; return new uint8_t(1); }
    bool presentDirect(void*, uint32_t) override { ++shown; drawnFor.push_back(chip.inPicture); return true; }
    void destroyContext(void* p) override { delete static_cast<uint8_t*>(p); }
    bool makeCurrent(void*) override { return true; }
    void* proc(void*, const char* n) override {
        static const std::map<std::string, void*> all = {
            {"glGetIntegerv", reinterpret_cast<void*>(&getIntegerv)}, {"glBindRenderbuffer", reinterpret_cast<void*>(&bindRenderbuffer)},
            {"glBindFramebuffer", reinterpret_cast<void*>(&bindFramebuffer)}, {"glBindTexture", reinterpret_cast<void*>(&bindTexture)},
            {"glDeleteFramebuffers", reinterpret_cast<void*>(&deleteFramebuffers)}, {"glFramebufferRenderbuffer", reinterpret_cast<void*>(&framebufferRenderbuffer)},
            {"glFramebufferTexture2D", reinterpret_cast<void*>(&framebufferTexture2D)}, {"glGetFramebufferAttachmentParameteriv", reinterpret_cast<void*>(&attachment)},
            {"glGetRenderbufferParameteriv", reinterpret_cast<void*>(&bufferParameter)}, {"glRenderbufferStorage", reinterpret_cast<void*>(&renderbufferStorage)},
            {"glViewport", reinterpret_cast<void*>(&viewport)}, {"glDrawRangeElementsBaseVertex", reinterpret_cast<void*>(&drawFromBase)}, {"glPixelStorei", reinterpret_cast<void*>(&pixelStorei)}, {"glGetError", reinterpret_cast<void*>(&getError)},
            {"glTexImage2D", reinterpret_cast<void*>(&texImage2D)}, {"glTexSubImage2D", reinterpret_cast<void*>(&texSubImage2D)},
            {"glCopyTexImage2D", reinterpret_cast<void*>(&copyTexImage2D)}, {"glCopyTexSubImage2D", reinterpret_cast<void*>(&copyTexSubImage2D)},
            {"glReadPixels", reinterpret_cast<void*>(&readPixels)}, {"glBlitFramebuffer", reinterpret_cast<void*>(&blitFramebuffer)},
            {"glRenderbufferStorageMultisample", reinterpret_cast<void*>(&renderbufferStorageMultisample)}, {"glGenFramebuffers", reinterpret_cast<void*>(&makeNames)},
            {"glGenRenderbuffers", reinterpret_cast<void*>(&makeNames)}, {"glDeleteRenderbuffers", reinterpret_cast<void*>(&deleteRenderbuffers)},
            {"glIsEnabled", reinterpret_cast<void*>(&isEnabled)}, {"glEnable", reinterpret_cast<void*>(&enable)}, {"glDisable", reinterpret_cast<void*>(&disable)},
            {"glDrawArrays", reinterpret_cast<void*>(&drawArrays)}, {"glClear", reinterpret_cast<void*>(&clear)}, {"glColorMask", reinterpret_cast<void*>(&colorMask)}};
        const auto it = all.find(n);
        return it == all.end() ? nullptr : it->second;
    }
    bool drawableStorage(void*, uint32_t, int w, int h, bool& handled) override { handled = true; made.push_back({w, h}); chip.buffers[chip.rb] = {w, h}; return true; }
};

struct Game {
    std::shared_ptr<Screen> screen = std::make_shared<Screen>();
    Process p;
    CPU::Cpu& cpu;
    ObjC::Runtime& r;
    uint32_t cls, context, stack;
    explicit Game(uint32_t display) : p(config(screen, display)), cpu(p.mainThread().cpu), r(ObjC::rt(p)) {
        chip = {};
        stack = p.heap().allocZeroed(64 << 10);
        cpu.r[CPU::kSP] = stack + (64 << 10) - 256;
        cls = r.getClass("EAGLContext");
        context = uint32_t(r.send(cpu, ObjC::id(r.send(cpu, ObjC::id(cls), r.selAlloc)), "initWithAPI:", {2}));
        r.send(cpu, ObjC::id(cls), "setCurrentContext:", {context});
    }
    ~Game() { r.send(cpu, ObjC::id(cls), "setCurrentContext:", {0}); }
    static ProcessConfig config(const std::shared_ptr<Screen>& screen, uint32_t display) {
        ProcessConfig c;
        c.homePath = "/tmp/hvm_larger_picture";
        c.hostGL = screen;
        c.resolutionScale = 3;
        c.displayShortSidePixels = display;
        return c;
    }
    void gl(const char* name, std::vector<uint32_t> args) { p.callGuest(cpu, *p.lookupSymbol(name), args); }
    void drawable(int w, int h) { gl("_glBindRenderbuffer", {0x8D41, 1}); HostGL::renderbufferStorageFromDrawable(p, context, 0x5151, w, h); }
    void show(uint32_t fbo) { gl("_glBindFramebuffer", {0x8D40, fbo}); gl("_glFramebufferRenderbuffer", {0x8D40, 0x8CE0, 0x8D41, 1}); }
};

// What Angry Birds does, on a phone and on an iPad: the picture came out in a ninth, or a quarter, of the screen.
void viewports(const Check& check) {
    Game g(1206);
    g.drawable(320, 480);
    g.gl("_glBindFramebuffer", {0x8D40, 7});
    g.gl("_glViewport", {0, 0, 320, 480});
    const Area before = chip.viewport;
    g.gl("_glFramebufferRenderbuffer", {0x8D40, 0x8CE0, 0x8D41, 1});
    check(before == Area{0, 0, 320, 480} && chip.viewport == Area{0, 0, 960, 1440}, "larger picture: it fills the screen, also when the game says how large before it connects the two");
    // Another framebuffer takes the place of the one that is deleted.
    const uint32_t name = g.p.heap().allocZeroed(4);
    g.p.mem().write<uint32_t>(name, 7);
    g.gl("_glDeleteFramebuffers", {1, name});
    check(chip.fbo == 0 && chip.viewport == Area{0, 0, 320, 480}, "larger picture: what isn't the screen has its own size, also after a framebuffer is gone");
    g.show(8);
    const Area again = chip.viewport;
    g.gl("_glFramebufferTexture2D", {0x8D40, 0x8CE0, 0x0DE1, 5, 0});
    check(again == Area{0, 0, 960, 1440} && chip.viewport == Area{0, 0, 320, 480}, "larger picture: a texture that takes the screen's place is as large as it was made");
}

// A pause page that shows the game behind it, darker: the game copies its screen for that.
void copies(const Check& check) {
    Game g(1206);
    g.drawable(320, 480);
    g.show(7);
    g.gl("_glBindTexture", {0x0DE1, 5});
    g.gl("_glCopyTexImage2D", {0x0DE1, 0, 0x1908, 0, 0, 320, 480, 0});
    check(chip.copied == Area{0, 0, 960, 1440} && chip.textures[5] == Size{960, 1440}, "larger picture: a copy of the screen is all of it");
    g.gl("_glCopyTexSubImage2D", {0x0DE1, 0, 10, 20, 30, 40, 50, 60});
    check(chip.copied == Area{90, 120, 150, 180} && chip.copiedTo == Size{30, 60}, "larger picture: a part of the screen goes to its place in such a copy");
    g.gl("_glBindTexture", {0x0DE1, 6});
    g.gl("_glTexImage2D", {0x0DE1, 0, 0x1908, 320, 480, 0, 0x1908, 0x1401, 0});
    g.gl("_glCopyTexSubImage2D", {0x0DE1, 0, 0, 0, 0, 0, 320, 480});
    check(chip.textures[6] == Size{960, 1440} && chip.copied == Area{0, 0, 960, 1440}, "larger picture: also a copy into a texture that was made for it");
    // With sides that are powers of two, a chip of that time may ask for just that, and three times as much isn't one.
    g.gl("_glBindTexture", {0x0DE1, 9});
    g.gl("_glCopyTexImage2D", {0x0DE1, 0, 0x1907, 8, 16, 64, 32, 0});
    const auto pixel = [](int x, int y) { const size_t at = size_t(y * chip.handedSize.first + x) * 3; return std::array<int, 3>{chip.handed[at], chip.handed[at + 1], chip.handed[at + 2]}; };
    const bool whole = chip.handedSize == Size{64, 32} && chip.handed.size() == 64 * 32 * 3;
    check(whole && pixel(0, 0) == std::array<int, 3>{10, 18, 100} && pixel(63, 31) == std::array<int, 3>{73, 49, 100},
          "larger picture: a copy that has to keep its size is the same picture, only smaller");
    // Something of the game's own is in there already, and it stays.
    const uint32_t own = g.p.heap().allocZeroed(100 * 100 * 4);
    g.gl("_glBindTexture", {0x0DE1, 10});
    g.gl("_glTexImage2D", {0x0DE1, 0, 0x1908, 100, 100, 0, 0x1908, 0x1401, own});
    g.gl("_glCopyTexSubImage2D", {0x0DE1, 0, 5, 5, 0, 0, 20, 10});
    check(chip.textures[10] == Size{100, 100} && chip.handedSize == Size{20, 10}, "larger picture: and what was in the texture before stays there");
}

// The texture that grew for such a copy is still the game's, and it goes on using it with its own numbers.
void afterCopies(const Check& check) {
    Game g(1206);
    g.drawable(320, 480);
    g.show(7);
    g.gl("_glBindTexture", {0x0DE1, 5});
    g.gl("_glCopyTexImage2D", {0x0DE1, 0, 0x1908, 0, 0, 320, 480, 0});
    // Two pixels in a row that has room for more, as a sheet's part has.
    const uint32_t own = g.p.heap().allocZeroed(64);
    for (uint32_t i = 0; i < 16; ++i) g.p.mem().write<uint32_t>(own + i * 4, 0x01010101u * (i + 1));
    g.gl("_glTexSubImage2D", {0x0DE1, 0, 10, 20, 2, 2, 0x1908, 0x1401, own});
    const auto at = [](int x, int y) { return int(chip.handed[size_t(y * chip.handedSize.first + x) * 4]); };
    check(chip.handedTo == Size{30, 60} && chip.handedSize == Size{6, 6} && at(2, 2) == 1 && at(3, 0) == 2 && at(0, 3) == 3 && at(5, 5) == 4,
          "larger picture: what the game writes into a copy of the screen goes to its place there, three by three");
    chip.handedSize = {-1, -1};
    g.gl("_glTexSubImage2D", {0x0DE1, 0, 319, 0, 2, 2, 0x1908, 0x1401, own});
    g.gl("_glCopyTexSubImage2D", {0x0DE1, 0, 0, 479, 0, 0, 10, 2});
    check(chip.handedSize == Size{-1, -1} && chip.copied == Area{0, 0, 960, 1440} && g.p.callGuest(g.cpu, *g.p.lookupSymbol("_glGetError"), {}) == 0x0501,
          "larger picture: and what is outside of it is as wrong as ever");
    // From a picture of the game's own size into it.
    g.gl("_glBindTexture", {0x0DE1, 12});
    g.gl("_glTexImage2D", {0x0DE1, 0, 0x1908, 64, 64, 0, 0x1908, 0x1401, 0});
    g.gl("_glBindFramebuffer", {0x8D40, 8});
    g.gl("_glFramebufferTexture2D", {0x8D40, 0x8CE0, 0x0DE1, 12, 0});
    g.gl("_glBindTexture", {0x0DE1, 5});
    g.gl("_glCopyTexSubImage2D", {0x0DE1, 0, 10, 20, 3, 6, 6, 3});
    check(chip.handedTo == Size{30, 60} && chip.handedSize == Size{18, 9} && chip.handed[0] == 1 && chip.handed[2 * 4] == 1 && chip.handed[17 * 4] == 2,
          "larger picture: a copy from a smaller picture grows on its way");
    // Drawn into the screen and read from the smaller one: what is read says how large it is.
    g.gl("_glBindTexture", {0x0DE1, 13});
    g.gl("_glBindFramebuffer", {0x8CA9, 7});
    g.gl("_glBindFramebuffer", {0x8CA8, 8});
    g.gl("_glCopyTexImage2D", {0x0DE1, 0, 0x1908, 1, 2, 4, 4, 0});
    check(chip.copied == Area{1, 2, 4, 4}, "larger picture: a copy goes by the picture that it reads, not by the one that is drawn");
    g.gl("_glBindFramebuffer", {0x8CA9, 8});
    g.gl("_glBindFramebuffer", {0x8CA8, 7});
    g.gl("_glCopyTexImage2D", {0x0DE1, 0, 0x1908, 1, 2, 4, 5, 0});
    check(chip.copied == Area{3, 6, 12, 15}, "larger picture: also the other way round");
    g.gl("_glBlitFramebuffer", {1, 2, 5, 7, 10, 20, 14, 25, 0x4000, 0x2600});
    const Area fromScreen = chip.copied, intoSmall = chip.viewportOfCopy;
    g.gl("_glBindFramebuffer", {0x8D40, 7});
    g.gl("_glBlitFramebuffer", {1, 2, 5, 7, 5, 7, 1, 2, 0x4000, 0x2600});
    check(fromScreen == Area{3, 6, 12, 15} && intoSmall == Area{10, 20, 4, 5} && chip.copied == Area{3, 6, 12, 15} && chip.viewportOfCopy == Area{15, 21, -12, -15},
          "larger picture: a copy between two framebuffers takes the same part of the one to the same part of the other");
    // Smooth edges: the game draws with four samples for each pixel, and copies that into a texture of its own size.
    g.gl("_glBindRenderbuffer", {0x8D41, 3});
    g.gl("_glRenderbufferStorageMultisample", {0x8D41, 4, 0x8058, 320, 480});
    const bool smooth = chip.buffers[3] == Size{960, 1440} && chip.samples[3] == 4;
    g.gl("_glBindFramebuffer", {0x8CA8, 15});
    chip.fbos[15] = {0x8D41, 3};
    g.gl("_glBindFramebuffer", {0x8CA9, 8});
    g.gl("_glEnable", {0x0C11});
    g.gl("_glBlitFramebuffer", {1, 2, 5, 7, 5, 7, 1, 2, 0x4000, 0x2600});
    check(smooth && chip.refused == 0 && chip.cut == 0 && chip.between == Area{3, 6, 12, 15} && chip.copied == Area{3, 6, 12, 15} && chip.viewportOfCopy == Area{5, 7, -4, -5},
          "larger picture: one with smooth edges gets the size it needs on its way, as no chip copies that at another size");
    check(chip.readFbo == 15 && chip.fbo == 8 && chip.rb == 3 && chip.cuts && chip.buffers.count(int32_t(chip.made)) + chip.buffers.count(int32_t(chip.made) - 1) == 0,
          "larger picture: and all that the game had set is as before");
    const auto error = [&] { return uint32_t(g.p.callGuest(g.cpu, *g.p.lookupSymbol("_glGetError"), {})); };
    const uint32_t none = error();
    chip.fails = true;
    g.gl("_glBlitFramebuffer", {1, 2, 5, 7, 5, 7, 1, 2, 0x4000, 0x2600});
    chip.fails = false;
    const uint32_t its = error();
    check(none == 0 && its == 0x0506 && error() == 0, "larger picture: a game hears what went wrong with its own copy, and nothing of what is done for it");
    g.gl("_glDisable", {0x0C11});
    // The screen is made anew at its own size. The copy from before is still as large as it was.
    g.gl("_glBindFramebuffer", {0x8D40, 14});
    g.drawable(1206, 1809);
    g.gl("_glViewport", {0, 0, 320, 480});
    const Area plain = chip.viewport;
    g.gl("_glFramebufferTexture2D", {0x8D40, 0x8CE0, 0x0DE1, 5, 0});
    check(g.screen->made.back() == Size{1206, 1809} && plain == Area{0, 0, 320, 480} && chip.viewport == Area{0, 0, 960, 1440},
          "larger picture: drawing into such a copy fills it, also when the screen itself is no larger any more");
    // A driver without this call leaves the texture alone, and so it is still as large.
    g.gl("_glBindTexture", {0x0DE1, 5});
    g.gl("_glTexStorage2DEXT", {0x0DE1, 1, 0x8058, 64, 64});
    g.gl("_glTexSubImage2D", {0x0DE1, 0, 10, 20, 2, 2, 0x1908, 0x1401, own});
    check(chip.handedTo == Size{30, 60} && chip.handedSize == Size{6, 6}, "larger picture: a call that this driver doesn't have changes no texture");
    // Its number is given to another texture.
    const uint32_t name = g.p.heap().allocZeroed(4);
    g.p.mem().write<uint32_t>(name, 5);
    g.gl("_glDeleteTextures", {1, name});
    g.gl("_glBindTexture", {0x0DE1, 5});
    g.gl("_glTexSubImage2D", {0x0DE1, 0, 10, 20, 2, 2, 0x1908, 0x1401, own});
    check(chip.handedTo == Size{10, 20} && chip.handedSize == Size{2, 2}, "larger picture: a new texture has its own size, whatever had its number before");
    // More than a phone has memory for. The driver may say what it thinks of that.
    g.gl("_glBindTexture", {0x0DE1, 9});
    g.gl("_glCopyTexImage2D", {0x0DE1, 0, 0x1908, 0, 0, 32768, 32768, 0});
    check(chip.copied == Area{0, 0, 32768, 32768}, "larger picture: nothing is made ready for a copy that can't be");
}

// Three times as large is more than twice the work of two times, for a sixteenth that nobody sees.
void enough(const Check& check) {
    const auto factor = [](int w, int h, uint32_t display) { Game g(display); g.drawable(w, h); return g.screen->made.back().first / w; };
    Game changes(1320);
    const int none = HostGL::drawnScale(changes.p);
    changes.drawable(320, 480);
    const int small = HostGL::drawnScale(changes.p);
    changes.gl("_glBindRenderbuffer", {0x8D41, 2});
    HostGL::renderbufferStorageFromDrawable(changes.p, changes.context, 0x5151, 1536, 2048);
    check(none == 0 && small == 3 && HostGL::drawnScale(changes.p) == 1, "larger picture: how much larger it is goes by the screen that is there now");
    check(factor(640, 1136, 1320) == 2 && factor(1136, 640, 1290) == 2 && factor(640, 1136, 1206) == 2, "larger picture: twice is enough for the largest phones");
    check(factor(320, 480, 1320) == 3 && factor(320, 480, 640) == 2 && factor(768, 1024, 1206) == 2 && factor(1536, 2048, 1320) == 1, "larger picture: a small one grows as far as it helps");
    check(enoughFor(640, 1360) == 2 && enoughFor(640, 1370) == 3 && enoughFor(640, 0) == 1 && enoughFor(0, 1206) == 1, "larger picture: a sixteenth is the most that is left out");
}

// Fast forward: what the display has no time for isn't drawn either, and what it shows is always all there.
void leftOut(const Check& check) {
    struct Played { int frames = 0, drawn = 0, elsewhere = 0, shown = 0; bool whole = true; };
    enum class Kind { Plain, ReadsScreen, ReadsBeside, Blits, NeverClears, Slow, Keeps, Masked, Attaches, Touched, FromBase };
    const auto plays = [](double speed, Kind kind) {
        Game g(1206);
        g.gl("_glBindRenderbuffer", {0x8D41, 1});
        HostGL::renderbufferStorageFromDrawable(g.p, g.context, 0x5151, 320, 480, kind == Kind::Keeps);
        g.show(7);
        g.gl("_glBindFramebuffer", {0x8D40, 8});
        g.gl("_glFramebufferTexture2D", {0x8D40, 0x8CE0, 0x0DE1, 5, 0});
        g.p.setTouchHandler([](TouchPhase, float, float, uint32_t) {});
        const uint32_t pixel = g.p.heap().allocZeroed(4);
        g.p.setSpeed(speed);
        Played r;
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        while (std::chrono::steady_clock::now() < until) {
            chip.inPicture = chip.elsewhere = 0;
            g.gl("_glBindFramebuffer", {0x8D40, 8});
            g.gl("_glClear", {0x4000});
            g.gl("_glDrawArrays", {4, 0, 3});
            g.gl("_glBindFramebuffer", {0x8D40, 7});
            if (kind == Kind::Touched) g.p.injectTouch(r.frames % 2 ? TouchPhase::Ended : TouchPhase::Began, 1, 1, 1);
            if (kind == Kind::Masked) g.gl("_glColorMask", {0, 0, 0, 0});
            if (kind != Kind::NeverClears) g.gl("_glClear", {0x4100});
            if (kind == Kind::Masked) g.gl("_glColorMask", {1, 1, 1, 1});
            if (kind == Kind::Attaches) {   // the same framebuffer, for something else first
                g.gl("_glFramebufferTexture2D", {0x8D40, 0x8CE0, 0x0DE1, 5, 0});
                g.gl("_glDrawArrays", {4, 0, 3});
                g.gl("_glFramebufferRenderbuffer", {0x8D40, 0x8CE0, 0x8D41, 1});
            }
            for (int i = 0; i < 10; ++i) {
                if (kind == Kind::FromBase) g.gl("_glDrawRangeElementsBaseVertex", {4, 0, 9, 3, 0x1403, pixel, 7});
                else g.gl("_glDrawArrays", {4, 0, 3});
            }
            if (kind == Kind::ReadsScreen) g.gl("_glReadPixels", {0, 0, 1, 1, 0x1908, 0x1401, pixel});
            if (kind == Kind::ReadsBeside) {   // the screen is read while something else is to be drawn
                g.gl("_glBindFramebuffer", {0x8CA9, 8});
                g.gl("_glReadPixels", {0, 0, 1, 1, 0x1908, 0x1401, pixel});
                g.gl("_glBindFramebuffer", {0x8CA9, 7});
            }
            if (kind == Kind::Blits) {   // the screen goes into a texture
                g.gl("_glBindFramebuffer", {0x8CA9, 8});
                g.gl("_glBlitFramebuffer", {0, 0, 320, 480, 0, 0, 320, 480, 0x4000, 0x2600});
                g.gl("_glBindFramebuffer", {0x8CA9, 7});
            }
            if (kind == Kind::Slow) std::this_thread::sleep_for(std::chrono::milliseconds(16));
            uint32_t layer = 0; int w = 0, h = 0; std::vector<uint8_t> rgba; bool direct = false;
            r.whole &= HostGL::presentRenderbuffer(g.p, g.context, layer, w, h, rgba, direct) && direct;
            ++r.frames;
            r.drawn += chip.inPicture;
            r.elsewhere += chip.elsewhere;
        }
        r.shown = g.screen->shown;
        for (int calls : g.screen->drawnFor) r.whole &= calls == 10;
        return r;
    };
    const Played quick = plays(4, Kind::Plain);
    check(quick.whole && quick.shown >= 8 && quick.frames > 2 * quick.shown, "fast forward: every picture that is shown is all there");
    check(quick.drawn < quick.frames * 10 * 2 / 3 && quick.elsewhere == quick.frames, "fast forward: one that nobody sees isn't drawn, only what the game may need later");
    const Played shifted = plays(4, Kind::FromBase);
    check(shifted.whole && shifted.drawn < shifted.frames * 10 * 2 / 3, "fast forward: nor is one whose corners are counted from another place");
    const Played plain = plays(1, Kind::Plain), slow = plays(4, Kind::Slow);
    check(plain.whole && plain.drawn == plain.frames * 10 && slow.whole && slow.drawn == slow.frames * 10 && slow.shown >= slow.frames - 1,
          "fast forward: at the game's own speed, or when it is slow, nothing is left out");
    const Played beside = plays(4, Kind::ReadsBeside);
    check(beside.whole && beside.drawn == beside.frames * 10, "fast forward: so does one that reads the screen while it draws into something else");
    const Played blits = plays(4, Kind::Blits);
    check(blits.whole && blits.drawn == blits.frames * 10, "fast forward: and one that copies its screen into another framebuffer");
    const Played reads = plays(4, Kind::ReadsScreen), never = plays(4, Kind::NeverClears);
    check(reads.whole && reads.drawn == reads.frames * 10 && never.whole && never.drawn == never.frames * 10,
          "fast forward: a game that looks at its own screen, or adds to it, gets every picture");
    const Played keeps = plays(4, Kind::Keeps), masked = plays(4, Kind::Masked), touched = plays(4, Kind::Touched), attaches = plays(4, Kind::Attaches);
    check(keeps.whole && keeps.drawn == keeps.frames * 10 && masked.whole && masked.drawn == masked.frames * 10,
          "fast forward: so does one that asked for its last picture to stay, and one whose clear leaves something of it");
    check(touched.whole && touched.drawn == touched.frames * 10, "fast forward: right after a touch everything is drawn, as the game may look what is under the finger");
    check(attaches.whole && attaches.elsewhere == attaches.frames * 2, "fast forward: what goes to a texture is drawn, also when the screen's framebuffer is used for it");
}

// "Sharper 2D" has nothing to do for a picture that is as large as the display: it goes to the screen as it is, and not by way
// of another context, which costs a game a part of each frame.
void nothingToFinish(const Check& check) {
    const auto screen = std::make_shared<Screen>();
    const auto finishing = finishingPlatform(screen, {Look::None, true}, 1206, [] { return 1; }, true);
    bool desktop = false, handled = false;
    void* game = finishing->createContext(2, nullptr, desktop);
    const bool stored = finishing->drawableStorage(game, 7, 1206, 2622, handled) && handled;
    const bool shown = finishing->presentDirect(game, 7);
    check(stored && shown && screen->contexts == 1 && screen->shown == 1 && screen->made == std::vector<Size>{{1206, 2622}},
          "larger picture: one that is large enough goes straight to the screen");
    finishing->destroyContext(game);
}

} // namespace

int runLargerPictureTests(const Check& check) {
    viewports(check);
    copies(check);
    afterCopies(check);
    enough(check);
    nothingToFinish(check);
    leftOut(check);
    return 0;
}
