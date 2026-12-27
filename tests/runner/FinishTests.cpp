// "Sharper 2D" and the looks (runtime/gl/Finish.hpp): the maths on the processor, what the platform does with a game's
// contexts and buffers, and, where there is an OpenGL driver, the shaders against the processor's picture.
#include "runtime/gl/Finish.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <thread>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;

namespace {

using Check = std::function<void(bool, const char*)>;
using Color = std::array<int, 3>;

Color at(const Pixels& p, int x, int y) {   // y from the top, as someone looking at it counts
    const uint8_t* c = p.rgba.data() + size_t((p.bottomUp ? p.height - 1 - y : y) * p.width + x) * 4;
    return {c[0], c[1], c[2]};
}
template <class F> Pixels painted(int w, int h, F&& colour, bool bottomUp = false) {
    Pixels p{w, h, std::vector<uint8_t>(size_t(w) * size_t(h) * 4, 255), bottomUp};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Color c = colour(x, y);
            for (int i = 0; i < 3; ++i) p.rgba[size_t((bottomUp ? h - 1 - y : y) * w + x) * 4 + size_t(i)] = uint8_t(c[size_t(i)]);
        }
    return p;
}
int far(Color a, Color b) { return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])}); }
int bright(Color c) { return (c[0] * 3 + c[1] * 6 + c[2]) / 10; }

// A disc: edges in every direction.
Pixels disc(int side, bool bottomUp = false) {
    return painted(side, side, [&](int x, int y) {
        const double r = std::hypot(x + 0.5 - side / 2.0, y + 0.5 - side / 2.0), in = std::clamp(side * 0.35 - r + 0.5, 0.0, 1.0);
        return Color{int(30 + 200 * in), int(60 + 100 * in), int(200 - 150 * in)};
    }, bottomUp);
}

void sharper(const Check& check) {
    const Pixels small = disc(48);
    const Pixels soft = finishPicture(small, {}, 4), sharp = finishPicture(small, {Look::None, true}, 4);
    check(soft.width == 192 && sharp.height == 192 && !soft.empty() && !sharp.empty(), "a picture is enlarged by the factor");
    check(finishPicture(small, {}, 1).rgba == small.rgba, "nothing chosen and nothing enlarged leaves a picture as it is");
    // How far both are from the disc that the artist had in mind.
    const auto off = [&](const Pixels& p) {
        double sum = 0;
        for (int y = 0; y < 192; ++y)
            for (int x = 0; x < 192; ++x) {
                const double r = std::hypot(x + 0.5 - 96, y + 0.5 - 96), in = std::clamp(192 * 0.35 - r + 0.5, 0.0, 1.0);
                sum += std::abs(at(p, x, y)[0] - (30 + 200 * in));
            }
        return sum / (192 * 192);
    };
    const double a = off(soft), b = off(sharp);
    if (!(b < a * 0.75)) std::printf("    a round edge: soft is %.3f off, sharp %.3f\n", a, b);
    check(b < a * 0.75, "a round edge comes out closer to a true one than by plain stretching");
    int low = 255, high = 0;
    for (int i = 0; i < 192 * 192; ++i) { low = std::min(low, int(sharp.rgba[size_t(i) * 4])); high = std::max(high, int(sharp.rgba[size_t(i) * 4])); }
    if (low < 14 || high > 246) std::printf("    the edge's borders: %d and %d\n", low, high);
    check(low >= 14 && high <= 246, "no edge gets a glaring border");   // from 30 and 230
    const Pixels flat = painted(20, 20, [](int, int) { return Color{12, 130, 255}; });
    const Pixels large = finishPicture(flat, {Look::None, true}, 3);
    int worst = 0;
    for (int y = 0; y < 60; ++y) for (int x = 0; x < 60; ++x) worst = std::max(worst, far(at(large, x, y), {12, 130, 255}));
    check(worst <= 1, "one colour stays that colour");
    const Pixels ends = finishPicture(painted(16, 16, [](int x, int) { return x < 8 ? Color{0, 0, 0} : Color{255, 255, 255}; }), {Look::None, true}, 4);
    check(at(ends, 8, 30) == Color{0, 0, 0} && at(ends, 56, 30) == Color{255, 255, 255}, "black stays black and white stays white");

    check(finishFactor(320, 480, 1206) == 4 && finishFactor(640, 960, 1206) == 2 && finishFactor(960, 640, 1170) == 2 &&
              finishFactor(768, 1024, 1206) == 2 && finishFactor(1206, 2622, 1206) == 1 && finishFactor(1300, 1300, 1206) == 1,
          "a picture is enlarged just enough for the display");
    check(finishFactor(100, 100, 1206) == 4 && finishFactor(1100, 2200, 1206) == 1 && finishFactor(0, 5, 1206) == 1 && finishFactor(320, 480, 0) == 1,
          "and no further than a graphics chip can take");
    check(finishPicture({}, {Look::Vivid, true}, 2).empty() && finishPicture(small, {Look::Vivid, true}, 0).empty(), "no picture gives no picture");
}

void looks(const Check& check) {
    const std::pair<const char*, Look> kNames[] = {{"vivid", Look::Vivid}, {"old-tv", Look::OldTv}, {"comic", Look::Comic}, {"protan", Look::Protan}, {"deutan", Look::Deutan}, {"tritan", Look::Tritan}, {"none", Look::None}, {"", Look::None}, {"sepia", Look::None}};
    check(std::all_of(std::begin(kNames), std::end(kNames), [](const auto& n) { return lookNamed(n.first) == n.second; }), "a look is found by its name, and an unknown one is none");

    const auto one = [](Color c, Look look) { return at(finishPicture(painted(3, 3, [&](int, int) { return c; }), {look}, 1), 1, 1); };
    const Color dull = one({150, 110, 100}, Look::Vivid);
    check(dull[0] - dull[2] > 60 && one({128, 128, 128}, Look::Vivid)[0] == one({128, 128, 128}, Look::Vivid)[2], "vivid: colours get stronger, greys stay grey");
    check(one({0, 0, 0}, Look::Vivid) == Color{0, 0, 0} && one({255, 255, 255}, Look::Vivid) == Color{255, 255, 255}, "vivid: black and white stay");

    // Red and green of the same brightness for an eye without the first or second kind of cone.
    for (const Look look : {Look::Protan, Look::Deutan}) {
        const Color red = one({200, 60, 40}, look), green = one({90, 130, 40}, look);
        check(std::abs(red[2] - green[2]) > 40, look == Look::Protan ? "protan: red and green differ in blue now, which the player sees" : "deutan: red and green differ in blue now, which the player sees");
    }
    // 1 - 0.152 and 1 - 0.367 of a red is lost on these eyes; 0.7 of that, made visible, is where it shows.
    check(far(one({255, 0, 0}, Look::Protan), {255, 201, 201}) <= 2 && far(one({255, 0, 0}, Look::Deutan), {255, 176, 176}) <= 2, "each of the two gets the help for its own eyes");
    check(far(one({60, 90, 220}, Look::Tritan), {60, 90, 220}) > 20, "tritan: blue is moved to where the player sees it");
    for (const Look look : {Look::Protan, Look::Deutan, Look::Tritan})
        check(far(one({120, 120, 120}, look), {120, 120, 120}) < 4 && far(one({255, 255, 255}, look), {255, 255, 255}) < 4, "for colour-blind players: greys and white stay");

    // Old TV: dark lines from left to right for the player, whichever way the game is held.
    const auto lines = [](int up, bool bottomUp) {
        const Pixels tv = finishPicture(painted(270, 270, [](int, int) { return Color{200, 200, 200}; }, bottomUp), {Look::OldTv}, 4, up);
        int across = 0, down = 0;
        for (int i = 400; i < 600; ++i) {
            across = std::max(across, std::abs(bright(at(tv, i, 540)) - bright(at(tv, i + 1, 540))));
            down = std::max(down, std::abs(bright(at(tv, 540, i)) - bright(at(tv, 540, i + 1))));
        }
        return down > 20 && across < 4 ? '=' : across > 20 && down < 4 ? '|' : '?';
    };
    check(lines(0, false) == '=' && lines(2, false) == '=' && lines(0, true) == '=' && lines(1, false) == '|' && lines(3, false) == '|' && lines(1, true) == '|',
          "old TV: the lines run from left to right for the player");
    const auto upsideDown = [](bool bottomUp) { return finishPicture(painted(100, 101, [](int, int) { return Color{200, 200, 200}; }, bottomUp), {Look::OldTv}, 2); };
    const Pixels top = upsideDown(false), bottom = upsideDown(true);
    bool alike = true;
    for (int y = 0; y < 202; ++y) alike = alike && far(at(top, 100, y), at(bottom, 100, y)) <= 1;
    check(alike, "old TV: the first line is at the top, however the graphics chip counts its rows");
    check(finishNumbers(1170, 2532).period == 4 && finishNumbers(2532, 1170).period == 4 && finishNumbers(320, 480).period == 3 && finishNumbers(1170, 2532).reach == 4 && finishNumbers(300, 200).reach == 1,
          "about as many lines as a television has, and ink as thick on every screen");
    const Pixels tv = finishPicture(painted(270, 480, [](int, int) { return Color{200, 200, 200}; }), {Look::OldTv}, 4);
    const auto mean = [&](int x0, int y0) { int s = 0; for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) s += at(tv, x0 + x, y0 + y)[0]; return s / 256; };
    check(mean(2, 2) < mean(540, 960) - 30 && std::abs(mean(540, 960) - 200) < 12, "old TV: darker in the corners, as bright as before in the middle");

    // Comic: ink along the edges, and fewer shades.
    const Pixels ink = finishPicture(disc(320), {Look::Comic, true}, 2);   // as large as a game's
    int darkest = 255;
    for (int x = 0; x < 640; ++x) darkest = std::min(darkest, bright(at(ink, x, 320)));
    if (darkest >= 12) std::printf("    the ink's brightness: %d\n", darkest);
    check(darkest < 12 && at(ink, 320, 320)[0] > 150, "comic: an edge gets a black line, and the inside doesn't");
    const Pixels ramp = finishPicture(painted(256, 8, [](int x, int) { return Color{x, x, x}; }), {Look::Comic}, 1);
    std::map<int, int> shades;
    for (int x = 0; x < 256; ++x) ++shades[at(ramp, x, 4)[0]];
    check(std::count_if(shades.begin(), shades.end(), [](const auto& s) { return s.second > 8; }) == 6, "comic: six shades from black to white");
}

void overlays(const Check& check) {
    // Half see-through, not there at all, and a grey one.
    std::vector<uint8_t> p{75, 55, 50, 128, 9, 9, 9, 0, 128, 128, 128, 255, 75, 55, 50, 128};
    const std::vector<uint8_t> before = p;
    finishColours(p.data(), 4, Look::Vivid);
    const Pixels full = finishPicture(painted(1, 1, [](int, int) { return Color{149, 110, 100}; }), {Look::Vivid}, 1);
    check(std::abs(p[0] - full.rgba[0] * 128 / 255) <= 1 && std::abs(p[2] - full.rgba[2] * 128 / 255) <= 1 && p[3] == 128 && p[0] <= 128, "what lies over the game gets the same colours, and stays as see-through as it was");
    check(!std::memcmp(&p[4], &before[4], 4) && !std::memcmp(&p[12], &p[0], 4), "nothing appears where nothing was");
    std::vector<uint8_t> q = before;
    finishColours(q.data(), 4, Look::Comic);
    finishColours(q.data(), 4, Look::OldTv);
    finishColours(q.data(), 4, Look::None);
    check(q == before, "text and buttons over the game get no lines and no ink");
    finishColours(q.data(), 4, Look::Deutan);
    const std::vector<uint8_t> deutan = q;
    q = before;
    finishColours(q.data(), 4, Look::Vivid);
    check(q == p && deutan != p, "another look starts afresh");
    // Many colours, more than are remembered at once.
    std::vector<uint8_t> many, single;
    for (int i = 0; i < 300000; ++i) { const int v = i * 53; many.insert(many.end(), {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), 255}); }
    std::vector<uint8_t> again = many;
    finishColours(many.data(), many.size() / 4, Look::Vivid);
    bool same = true;
    for (size_t i = 0; i < again.size(); i += 4 * 997) {
        const Pixels c = finishPicture(Pixels{1, 1, {again.begin() + long(i), again.begin() + long(i) + 4}, false}, {Look::Vivid}, 1);
        same = same && !std::memcmp(c.rgba.data(), &many[i], 3);
    }
    check(same, "a colour that is remembered is never mistaken for another");
}

void upright(const Check& check) {
    const float asIs[6] = {1 / 320.f, 0, 0, 1 / 480.f, 0, 0}, turned[6] = {0, 1 / 480.f, -1 / 320.f, 0, 1, 0}, nowhere[6] = {}, flat[6] = {0, -1, 0, 1, 0, 0};
    check(upFor(asIs, 1) == 0 && upFor(asIs, 2) == 2 && upFor(asIs, 3) == 1 && upFor(asIs, 4) == 3, "up for the player, of a game that draws on the upright screen");
    check(upFor(turned, 3) == 0 && upFor(turned, 4) == 2 && upFor(turned, 1) == 3, "and of one that draws sideways");
    check(upFor(nowhere, 3) == 0 && upFor(flat, 3) == 0, "a drawable without a place is taken as upright");
}

// ---- What the platform does with a game's contexts, on a driver that only keeps books.
struct Books {
    std::set<void*> alive;
    void* current = nullptr;
    int made = 0;
    std::vector<std::string> log;
    std::map<uint32_t, std::array<float, 6>> placed;
    std::vector<uint32_t> released;
    uint32_t bound = 0, names = 100;
    bool direct = true, refuseShaders = false, native = true, full = false;
    std::map<void*, uint32_t> buffer;                 // the renderbuffer bound in each context
    std::map<uint32_t, uint32_t> screen;              // the one behind each drawable
    std::map<void*, void*> shares;                    // each context, and the first of those that it shares with
    std::map<void*, std::set<uint32_t>> kept;         // textures, framebuffers, renderbuffers and buffers that were asked for or just used
    bool counted = false;                             // one of the finishing context's could be a number that a game uses by itself
    bool noNames = false, noLarge = false;            // a driver that knows only the names it gave, or has no room for a larger texture
    bool fromHighest = false;                         // or that goes on from the highest name in use
    std::map<void*, uint32_t> texture;
    uint32_t attached = 0;                            // the texture behind the framebuffer that is bound
    int32_t widest = 0;
    bool right = true;                                // a drawable was only shown with its own buffer bound
    static constexpr uint32_t kOwn = 0x40000000;
    void use(uint32_t name) {
        if (!name) return;
        names_().insert(name);
        counted = counted || name < kOwn;
    }
    uint32_t give() {
        const uint32_t name = fromHighest && !names_().empty() ? *names_().rbegin() + 1 : ++names;
        names_().insert(name);
        return name;
    }
    size_t held() const {
        size_t n = 0;
        for (const auto& [root, all] : kept) n += all.size();
        return n;
    }
    std::set<uint32_t>& names_() { return kept[shares[current]]; }
};
Books* books = nullptr;
std::string whose() { return books->current ? "c" + std::to_string(reinterpret_cast<uintptr_t>(books->current)) : "none"; }

struct BookPlatform final : HostGL::Platform {
    explicit BookPlatform(Books& b) : b(b) {}
    Books& b;
    const char* name() const override { return "books"; }
    void* createContext(int api, void* share, bool& desktop) override {
        desktop = false;
        void* c = reinterpret_cast<void*>(uintptr_t(++b.made));
        b.alive.insert(c);
        b.shares[c] = share ? b.shares[share] : c;
        b.log.push_back("create " + std::to_string(api) + (share ? " sharing" : ""));
        return c;
    }
    void destroyContext(void* c) override {
        b.alive.erase(c);
        void* const root = b.shares[c];
        b.shares.erase(c);
        if (std::none_of(b.shares.begin(), b.shares.end(), [&](const auto& s) { return s.second == root; })) b.kept.erase(root);
        if (c == reinterpret_cast<void*>(uintptr_t(b.made))) --b.made;   // one that only asked something doesn't count
    }
    bool makeCurrent(void* c) override { b.current = c; return !c || b.alive.contains(c); }
    bool drawableStorage(void*, uint32_t layer, int w, int h, bool& handled) override {
        handled = b.native;
        b.log.push_back("storage " + std::to_string(layer) + " " + std::to_string(w) + "x" + std::to_string(h) + " by " + whose());
        b.screen[layer] = b.buffer[b.current];
        return !b.full;
    }
    bool presentDirect(void* c, uint32_t layer) override {
        b.log.push_back("present " + std::to_string(layer) + " by c" + std::to_string(reinterpret_cast<uintptr_t>(c)) + (c == b.current ? "" : " (not current)"));
        if (b.screen.contains(layer)) b.right = b.right && b.screen[layer] == b.buffer[c];
        return b.direct;
    }
    void releaseLayer(uint32_t layer) override { b.released.push_back(layer); }
    void layerGeometry(uint32_t layer, const float u[6]) override { std::copy_n(u, 6, b.placed[layer].begin()); }
    void* proc(void*, const char* n) override {
        const std::string s = n;
        if (s == "glGetIntegerv") return reinterpret_cast<void*>(+[](uint32_t what, int32_t* v) { if (what == 0x8CA7) *v = int32_t(books->bound); });
        if (s == "glGetProgramiv") return reinterpret_cast<void*>(+[](uint32_t, uint32_t, int32_t* v) { *v = !books->refuseShaders; });
        if (s == "glCheckFramebufferStatus") return reinterpret_cast<void*>(+[](uint32_t) -> uint32_t {
            const bool unknown = books->noNames && books->attached >= Books::kOwn, tooLarge = books->noLarge && books->attached && books->widest > 500;
            return unknown || tooLarge ? 0x8CD6 : 0x8CD5;
        });
        if (s == "glBindFramebuffer") return reinterpret_cast<void*>(+[](uint32_t, uint32_t) { books->attached = 0; });
        if (s == "glFramebufferTexture2D") return reinterpret_cast<void*>(+[](uint32_t, uint32_t, uint32_t, uint32_t name, int32_t) { books->attached = name; });
        if (s == "glTexImage2D") return reinterpret_cast<void*>(+[](uint32_t, int32_t, int32_t, int32_t w, int32_t, int32_t, uint32_t, uint32_t, const void*) { books->widest = w; });
        if (s == "glBindTexture" || s == "glBindBuffer") return reinterpret_cast<void*>(+[](uint32_t, uint32_t name) { books->use(name); });
        if (s == "glCreateShader") return reinterpret_cast<void*>(+[](uint32_t) -> uint32_t { return ++books->names; });
        if (s == "glCreateProgram") return reinterpret_cast<void*>(+[]() -> uint32_t { return ++books->names; });
        if (s == "glGetUniformLocation") return reinterpret_cast<void*>(+[](uint32_t, const char*) -> int32_t { return 1; });
        if (s == "glBindRenderbuffer") return reinterpret_cast<void*>(+[](uint32_t, uint32_t name) { books->use(name); books->buffer[books->current] = name; });
        if (s == "glRenderbufferStorage") return reinterpret_cast<void*>(+[](uint32_t, uint32_t, int32_t w, int32_t h) { books->log.push_back("room for " + std::to_string(w) + "x" + std::to_string(h) + " by " + whose()); });
        if (s == "glFlush") return reinterpret_cast<void*>(+[] { books->log.push_back("flush by " + whose()); });
        if (s.starts_with("glDelete")) return reinterpret_cast<void*>(+[](int32_t n, const uint32_t* v) { while (n--) books->names_().erase(*v++); });
        if (s.starts_with("glGen")) return reinterpret_cast<void*>(+[](int32_t n, uint32_t* v) { while (n--) *v++ = books->give(); });
        if (s == "glFramebufferRenderbuffer")
            return reinterpret_cast<void*>(+[](uint32_t, uint32_t, uint32_t, uint32_t rb) { if (rb == books->bound) books->log.push_back("reads the game's " + std::to_string(rb) + " by " + whose()); });
        if (s == "glReadPixels") return reinterpret_cast<void*>(+[](int32_t, int32_t, int32_t w, int32_t h, uint32_t, uint32_t, void* to) { std::memset(to, 7, size_t(w) * size_t(h) * 4); });
        if (s == "glDrawArrays") return reinterpret_cast<void*>(+[](uint32_t, int32_t, int32_t) { books->log.push_back("draws by " + whose()); });
        return reinterpret_cast<void*>(+[] {});
    }
};
int count(const Books& b, const std::string& what) { return int(std::count(b.log.begin(), b.log.end(), what)); }

void contexts(const Check& check) {
    Books b;
    books = &b;
    const auto inner = std::make_shared<BookPlatform>(b);
    check(finishingPlatform(inner, {}, 1206).get() == inner.get() && !finishingPlatform(nullptr, {Look::Vivid}, 1206), "nothing chosen: the game keeps its own way to the screen");
    {
        auto p = finishingPlatform(inner, {Look::Vivid, true}, 1206);
        bool desktop = false, handled = true;
        check(!p->createContext(1, nullptr, desktop) && b.alive.empty(), "a game for OpenGL ES 1 is asked to run on OpenGL ES 2");
        void* game = p->createContext(3, nullptr, desktop);
        void* worker = p->createContext(3, game, desktop);
        p->makeCurrent(game);
        b.bound = 55;
        check(p->drawableStorage(game, 0, 320, 480, handled) && !handled && b.made == 2, "a buffer that isn't for the screen is the game's alone");
        handled = true;
        check(p->drawableStorage(game, 7, 320, 480, handled) && !handled && !count(b, "storage 7 320x480 by c1"), "the game draws into a buffer of its own");
        check(b.log.back() == "create 3 sharing" && b.made == 3, "one more context of the same kind shares it");
        const float unit[6] = {1 / 320.f, 0, 0, 1 / 480.f, 0.25f, 0};
        p->layerGeometry(7, unit);
        b.log.clear();
        const bool shown = p->presentDirect(game, 7);
        check(shown && b.current == game && b.log == std::vector<std::string>{"flush by c1", "storage 7 1280x1920 by c3", "reads the game's 55 by c3", "draws by c3", "draws by c3", "present 7 by c3"},
              "a frame is finished in that context, at the display's size, and the game's context is current again");
        const auto& at = b.placed[7];
        check(std::fabs(at[0] - 1 / 1280.f) < 1e-7f && std::fabs(at[3] - 1 / 1920.f) < 1e-7f && at[4] == 0.25f, "the larger picture sits where the game's would");
        b.log.clear();
        b.bound = 0;
        p->presentDirect(worker, 7);
        check(count(b, "present 7 by c3") == 1 && !count(b, "storage 7 1280x1920 by c3") && b.current == worker, "the next frame needs no new buffer, and another of the game's contexts can show it");
        b.bound = 55;

        // The game makes its drawable again, half as large.
        const size_t kept = b.held();
        check(!b.counted, "none of what it shares with the game has a number that a game would count to");
        p->makeCurrent(game);
        p->drawableStorage(game, 7, 640, 960, handled);
        b.log.clear();
        p->presentDirect(game, 7);
        check(count(b, "storage 7 1280x1920 by c3") == 1 && std::fabs(b.placed[7][0] - 1 / 640.f) < 1e-7f, "a drawable of another size gets a buffer that fits, and is placed anew");
        check(b.held() == kept, "what the old size needed is given back");
        // Another drawable, larger than the display: shown in turn with the first.
        p->drawableStorage(game, 9, 2000, 3000, handled);
        for (uint32_t layer : {7u, 9u, 7u, 9u}) p->presentDirect(game, layer);
        check(b.right && b.held() > kept, "with two drawables each is shown with its own buffer");
        p->releaseLayer(9);
        p->presentDirect(game, 7);
        check(b.held() == kept, "and what one had goes when the game gives it up");
        b.released.clear();
        int w = 0, h = 0;
        std::vector<uint8_t> rgba;
        check(!p->finished(7, w, h, rgba), "what the display showed isn't read back");
        b.direct = false;
        check(!p->presentDirect(game, 7) && p->finished(7, w, h, rgba) && w == 1280 && h == 1920 && rgba.size() == size_t(1280) * 1920 * 4 && !p->finished(7, w, h, rgba) && b.current == game,
              "without a display the finished frame can be fetched, once");
        b.direct = true;

        p->releaseLayer(7);
        b.log.clear();
        p->presentDirect(game, 7);
        check(b.released == std::vector<uint32_t>{7} && b.log == std::vector<std::string>{"present 7 by c1"}, "a drawable that the game gave up is given up");
        b.placed.erase(7);
        p->drawableStorage(game, 7, 320, 480, handled);
        p->presentDirect(game, 7);
        check(!b.placed.contains(7), "a later one with its number doesn't start in its place");

        void* other = p->createContext(2, nullptr, desktop);
        p->makeCurrent(other);
        p->drawableStorage(other, 8, 100, 100, handled);
        check(b.made == 5, "contexts that don't share get their own");
        p->destroyContext(worker);
        check(b.alive.contains(reinterpret_cast<void*>(uintptr_t(3))), "the finishing context stays while the game has one");
        p->destroyContext(game);
        check(!b.alive.contains(reinterpret_cast<void*>(uintptr_t(3))) && b.alive.contains(reinterpret_cast<void*>(uintptr_t(5))), "and goes with the last of its group");
        p->makeCurrent(nullptr);
        p->destroyContext(other);
        check(b.alive.empty(), "nothing is left behind");
    }
    {   // Where the system has no drawables of its own, an ordinary buffer holds the frame.
        b = {};
        b.native = false;
        auto p = finishingPlatform(inner, {Look::Vivid}, 640);
        bool desktop = false, handled = true;
        void* game = p->createContext(2, nullptr, desktop);
        p->makeCurrent(game);
        b.bound = 55;
        p->drawableStorage(game, 7, 320, 480, handled);
        check(p->presentDirect(game, 7) && count(b, "room for 640x960 by c2") == 1, "without drawables the finished frame has a buffer of its own");
        // And where there is one that finds no room, the frame isn't said to be shown.
        b.native = b.full = true;
        p->drawableStorage(game, 7, 160, 240, handled);
        b.log.clear();
        int w = 0, h = 0;
        std::vector<uint8_t> rgba;
        check(!p->presentDirect(game, 7) && !count(b, "present 7 by c2") && !p->finished(7, w, h, rgba) && b.current == game, "a drawable without room is not shown as if it had one");
        b.full = false;
        check(p->presentDirect(game, 7) && count(b, "present 7 by c2") == 1, "until there is room");
        p->destroyContext(game);
    }
    {   // Colours that are added to the whole frame later aren't added here as well.
        b = {};
        b.direct = false;
        int w = 0, h = 0;
        std::vector<uint8_t> rgba;
        bool desktop = false, handled = true;
        const auto fetched = [&](Finish finish) {
            auto p = finishingPlatform(inner, finish, 1206, {}, true);
            void* game = p->createContext(2, nullptr, desktop);
            p->makeCurrent(game);
            b.bound = 55;
            p->drawableStorage(game, 7, 320, 480, handled);
            const bool shown = p->presentDirect(game, 7), there = p->finished(7, w, h, rgba);
            p->destroyContext(game);
            return !shown && there;
        };
        check(!fetched({Look::Vivid}) && !fetched({Look::Deutan}), "a look that is only colours leaves the frame to whoever colours all of it");
        check(fetched({Look::Vivid, true}) && w == 1280 && fetched({Look::OldTv}) && fetched({Look::None, true}), "but a sharper or an old TV's picture can be fetched");
    }
    {   // A driver with habits of its own.
        bool desktop = false, handled = true;
        for (const bool names : {true, false}) {
            b = {};
            (names ? b.noNames : b.noLarge) = true;
            auto p = finishingPlatform(inner, {Look::Vivid, true}, 1206);
            void* game = p->createContext(2, nullptr, desktop);
            p->makeCurrent(game);
            b.bound = 55;
            p->drawableStorage(game, 7, 320, 480, handled);
            const bool shown = p->presentDirect(game, 7);
            check(!handled && shown && count(b, "present 7 by c2") == 1, names ? "one that knows only the names it gave gets those" : "without room for the enlarged picture it is shown all the same");
            check(names ? b.counted && count(b, "draws by c2") == 2 : count(b, "draws by c2") == 1, names ? "for everything" : "in one step");
            p->destroyContext(game);
        }
        b = {};
        b.fromHighest = true;
        auto p = finishingPlatform(inner, {Look::Vivid, true}, 1206);
        void* game = p->createContext(2, nullptr, desktop);
        p->makeCurrent(game);
        b.bound = 55;
        p->drawableStorage(game, 7, 320, 480, handled);
        const bool shown = p->presentDirect(game, 7);
        uint32_t next = 0;
        reinterpret_cast<void (*)(int32_t, uint32_t*)>(p->proc(game, "glGenTextures"))(1, &next);
        check(shown && b.current == game && count(b, "draws by c2") == 2 && next < 0x10000, "one that goes on from the highest name in use still gives the game small ones");
        p->destroyContext(game);
        check(b.alive.empty() && !b.held(), "and nothing is left behind there");
    }
    {   // The game makes its screen as large as the display: nothing is left to finish, and what that took is given back.
        bool desktop = false, handled = false;
        b = {};
        auto p = finishingPlatform(inner, {Look::None, true}, 1206);
        void* game = p->createContext(2, nullptr, desktop);
        p->makeCurrent(game);
        b.bound = 55;
        p->drawableStorage(game, 7, 320, 480, handled);
        const bool shown = p->presentDirect(game, 7);
        const size_t finished = b.held();
        p->drawableStorage(game, 7, 1206, 1809, handled);
        check(shown && b.current == game && b.held() + 5 == finished, "a picture that needs no finishing any more gives back what it took");
        p->destroyContext(game);
    }
    {   // A driver that refuses the shaders: better the game as it is than a black screen.
        b = {};
        b.refuseShaders = true;
        auto p = finishingPlatform(inner, {Look::Comic}, 1206);
        bool desktop = false, handled = true;
        void* game = p->createContext(2, nullptr, desktop);
        p->makeCurrent(game);
        b.bound = 55;
        p->drawableStorage(game, 7, 320, 480, handled);
        check(handled && count(b, "storage 7 320x480 by c1") == 1 && b.current == game, "without the shaders the game's own buffer goes to the screen");
        b.log.clear();
        check(p->presentDirect(game, 7) && b.log == std::vector<std::string>{"present 7 by c1"}, "and is shown as it is");
        p->destroyContext(game);
        check(b.alive.empty(), "nothing is left behind then either");
    }
    books = nullptr;
}

// ---- The shaders against the processor, on a real driver.
void shaders(const Check& check) {
    std::string why;
    const auto egl = HostGL::createEglPlatform(&why);
    if (!egl) { std::printf("    no OpenGL here (%s): the shaders aren't compared\n", why.c_str()); return; }
    // Colours, a slanted edge and a fine pattern, each a quarter; the way the graphics chip counts its rows.
    const Pixels game = painted(80, 120, [](int x, int y) {
        if (y < 60) return x < 40 ? Color{x * 6, y * 4, 255 - x * 6} : x * 2 + y < 150 ? Color{250, 210, 20} : Color{20, 60, 90};
        return x < 40 ? ((x / 2 + y / 3) % 2 ? Color{180, 40, 40} : Color{60, 160, 60}) : Color{128, 128, 128};
    }, true);
    struct Case { Finish finish; int display, held; bool later = false; };   // `later`: the colours are put on by whoever fetches it
    const Case cases[] = {{{Look::None, true}, 240, 1}, {{Look::Vivid, false}, 80, 1}, {{Look::Vivid, true}, 160, 1}, {{Look::OldTv, false}, 320, 1}, {{Look::OldTv, true}, 320, 3},
                          {{Look::Comic, false}, 80, 1}, {{Look::Comic, true}, 320, 4}, {{Look::Protan, false}, 160, 1}, {{Look::Deutan, false}, 80, 1}, {{Look::Tritan, true}, 160, 2},
                          {{Look::Vivid, true}, 240, 1, true}, {{Look::Protan, true}, 80, 1, true}};
    double worstMean = 0, worstOver = 0;
    bool sizes = true, errors = false, guest = true, small = true;
    int compared = 0;
    const auto report = [&] {
        if (!compared) return;
        check(sizes, "the graphics chip's pictures are as large as the processor's");
        check(sizes && worstMean <= 0.6 && worstOver <= 1.5, "and look the same, with every look, sharper or not, whichever way the game is held");
        check(guest && !errors, "and the game's own bindings are as it left them, without an error");
        check(small, "the numbers that the driver gives the game stay small");
        check(compared == int(std::size(cases)), "every one of them");
    };
    for (const Case& c : cases) {
        const auto p = finishingPlatform(egl, c.finish, c.display, [&] { return c.held; }, c.later);
        bool desktop = false, handled = true;
        void* context = p->createContext(2, nullptr, desktop);
        if (!context || !p->makeCurrent(context)) { std::printf("    no OpenGL context here: the shaders aren't compared\n"); return report(); }
#define FINISH_CALL(name, ...) reinterpret_cast<void (*)(__VA_ARGS__)>(p->proc(context, name))
        const auto gen = FINISH_CALL("glGenRenderbuffers", int, uint32_t*), genFb = FINISH_CALL("glGenFramebuffers", int, uint32_t*), genTex = FINISH_CALL("glGenTextures", int, uint32_t*);
        uint32_t rb = 0, fb[2] = {}, tex = 0;
        gen(1, &rb); genFb(2, fb); genTex(1, &tex);
        FINISH_CALL("glBindRenderbuffer", uint32_t, uint32_t)(0x8D41, rb);
        p->drawableStorage(context, 7, game.width, game.height, handled);
        FINISH_CALL("glRenderbufferStorage", uint32_t, uint32_t, int, int)(0x8D41, 0x8058, game.width, game.height);
        FINISH_CALL("glBindTexture", uint32_t, uint32_t)(0x0DE1, tex);
        FINISH_CALL("glTexImage2D", uint32_t, int, int, int, int, int, uint32_t, uint32_t, const void*)(0x0DE1, 0, 0x1908, game.width, game.height, 0, 0x1908, 0x1401, game.rgba.data());
        const auto bindFb = FINISH_CALL("glBindFramebuffer", uint32_t, uint32_t);
        const auto blit = FINISH_CALL("glBlitFramebuffer", int, int, int, int, int, int, int, int, uint32_t, uint32_t);
        if (!blit) { std::printf("    no OpenGL ES 3 here: the shaders aren't compared\n"); p->destroyContext(context); return report(); }
        bindFb(0x8CA8, fb[0]);
        FINISH_CALL("glFramebufferTexture2D", uint32_t, uint32_t, uint32_t, uint32_t, int)(0x8CA8, 0x8CE0, 0x0DE1, tex, 0);
        bindFb(0x8CA9, fb[1]);
        FINISH_CALL("glFramebufferRenderbuffer", uint32_t, uint32_t, uint32_t, uint32_t)(0x8CA9, 0x8CE0, 0x8D41, rb);
        blit(0, 0, game.width, game.height, 0, 0, game.width, game.height, 0x4000, 0x2600);
        const float unit[6] = {1.f / float(game.width), 0, 0, 1.f / float(game.height), 0, 0};
        p->layerGeometry(7, unit);
        Pixels drawn;
        drawn.bottomUp = true;
        const auto bufferData = FINISH_CALL("glBufferData", uint32_t, intptr_t, const void*, uint32_t);
        for (int frame = 0; frame < 2; ++frame) {
            p->presentDirect(context, 7);
            p->finished(7, drawn.width, drawn.height, drawn.rgba);
            // This game counts for itself: the next numbers are its own, without asking for them.
            const uint32_t red = 0xFF0000FF;
            for (uint32_t i = 1; !frame && i <= 4; ++i) {
                FINISH_CALL("glBindTexture", uint32_t, uint32_t)(0x0DE1, tex + i);
                FINISH_CALL("glTexImage2D", uint32_t, int, int, int, int, int, uint32_t, uint32_t, const void*)(0x0DE1, 0, 0x1908, 1, 1, 0, 0x1908, 0x1401, &red);
                FINISH_CALL("glBindRenderbuffer", uint32_t, uint32_t)(0x8D41, rb + i);
                FINISH_CALL("glRenderbufferStorage", uint32_t, uint32_t, int, int)(0x8D41, 0x8058, 1, 1);
                FINISH_CALL("glBindBuffer", uint32_t, uint32_t)(0x8892, i);
                bufferData(0x8892, 4, &red, 0x88E4);
            }
            FINISH_CALL("glBindTexture", uint32_t, uint32_t)(0x0DE1, tex);
            FINISH_CALL("glBindRenderbuffer", uint32_t, uint32_t)(0x8D41, rb);
        }
        uint32_t given[3] = {};
        genTex(1, &given[0]); gen(1, &given[1]);
        FINISH_CALL("glGenBuffers", int, uint32_t*)(1, &given[2]);
        for (const uint32_t name : given) small = small && name && name < 0x10000;
        int32_t bound[3] = {};
        const auto get = FINISH_CALL("glGetIntegerv", uint32_t, int32_t*);
        get(0x8CA7, &bound[0]); get(0x8CA6, &bound[1]); get(0x8069, &bound[2]);
        guest = guest && uint32_t(bound[0]) == rb && uint32_t(bound[1]) == fb[1] && uint32_t(bound[2]) == tex;
        errors = errors || reinterpret_cast<uint32_t (*)()>(p->proc(context, "glGetError"))();
#undef FINISH_CALL
        ++compared;
        const Pixels meant = finishPicture(game, {c.later ? Look::None : c.finish.look, c.finish.sharp}, finishFactor(game.width, game.height, c.display), upFor(unit, c.held));
        sizes = sizes && meant.width == drawn.width && meant.height == drawn.height && !drawn.empty();
        if (sizes) {
            double sum = 0, over = 0;
            for (size_t i = 0; i < meant.rgba.size(); ++i) { const int d = std::abs(int(meant.rgba[i]) - int(drawn.rgba[i])); sum += d; over += d > 6; }
            sum /= double(meant.rgba.size()); over *= 100 / double(meant.rgba.size());
            if (sum > 0.6 || over > 1.5) std::printf("    look %d%s%s at %d, held %d: %.2f off, %.2f%% by more than 6\n", int(c.finish.look), c.finish.sharp ? " sharp" : "", c.later ? ", colours later" : "", c.display, c.held, sum, over);
            worstMean = std::max(worstMean, sum); worstOver = std::max(worstOver, over);
        }
        p->makeCurrent(nullptr);
        p->destroyContext(context);
    }
    report();
}

} // namespace

int runFinishTests(const Check& check) {
    sharper(check);
    looks(check);
    overlays(check);
    upright(check);
    contexts(check);
    shaders(check);
    return 0;
}
