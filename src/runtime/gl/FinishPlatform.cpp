// "Sharper 2D" and the looks on the graphics chip: see finishingPlatform in Finish.hpp.
#include "runtime/gl/Finish.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>

namespace Hydrogen::Runtime {
namespace {

constexpr uint32_t kTexture2D = 0x0DE1, kRgba = 0x1908, kUnsignedByte = 0x1401, kFramebuffer = 0x8D40, kRenderbuffer = 0x8D41,
                   kColor0 = 0x8CE0, kComplete = 0x8CD5, kRenderbufferBinding = 0x8CA7, kArrayBuffer = 0x8892, kRgba8 = 0x8058;

struct Gl {
#define FINISH_GL(ret, name, params) ret (*name) params = nullptr;
#define FINISH_GL_TABLE \
    FINISH_GL(void, GenTextures, (int32_t, uint32_t*)) FINISH_GL(void, DeleteTextures, (int32_t, const uint32_t*)) \
    FINISH_GL(void, BindTexture, (uint32_t, uint32_t)) FINISH_GL(void, TexParameteri, (uint32_t, uint32_t, int32_t)) \
    FINISH_GL(void, TexImage2D, (uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void*)) \
    FINISH_GL(void, CopyTexSubImage2D, (uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t)) \
    FINISH_GL(void, GenFramebuffers, (int32_t, uint32_t*)) FINISH_GL(void, BindFramebuffer, (uint32_t, uint32_t)) \
    FINISH_GL(void, DeleteFramebuffers, (int32_t, const uint32_t*)) \
    FINISH_GL(void, FramebufferTexture2D, (uint32_t, uint32_t, uint32_t, uint32_t, int32_t)) \
    FINISH_GL(void, FramebufferRenderbuffer, (uint32_t, uint32_t, uint32_t, uint32_t)) \
    FINISH_GL(uint32_t, CheckFramebufferStatus, (uint32_t)) \
    FINISH_GL(void, GenRenderbuffers, (int32_t, uint32_t*)) FINISH_GL(void, BindRenderbuffer, (uint32_t, uint32_t)) \
    FINISH_GL(void, DeleteRenderbuffers, (int32_t, const uint32_t*)) \
    FINISH_GL(void, RenderbufferStorage, (uint32_t, uint32_t, int32_t, int32_t)) \
    FINISH_GL(uint32_t, CreateShader, (uint32_t)) FINISH_GL(void, ShaderSource, (uint32_t, int32_t, const char* const*, const int32_t*)) \
    FINISH_GL(void, CompileShader, (uint32_t)) FINISH_GL(uint32_t, CreateProgram, ()) FINISH_GL(void, AttachShader, (uint32_t, uint32_t)) \
    FINISH_GL(void, BindAttribLocation, (uint32_t, uint32_t, const char*)) FINISH_GL(void, LinkProgram, (uint32_t)) \
    FINISH_GL(void, GetProgramiv, (uint32_t, uint32_t, int32_t*)) FINISH_GL(void, UseProgram, (uint32_t)) \
    FINISH_GL(int32_t, GetUniformLocation, (uint32_t, const char*)) FINISH_GL(void, Uniform2f, (int32_t, float, float)) \
    FINISH_GL(void, Uniform1f, (int32_t, float)) \
    FINISH_GL(void, GenBuffers, (int32_t, uint32_t*)) FINISH_GL(void, BindBuffer, (uint32_t, uint32_t)) \
    FINISH_GL(void, BufferData, (uint32_t, intptr_t, const void*, uint32_t)) \
    FINISH_GL(void, VertexAttribPointer, (uint32_t, int32_t, uint32_t, uint8_t, int32_t, const void*)) \
    FINISH_GL(void, EnableVertexAttribArray, (uint32_t)) FINISH_GL(void, DrawArrays, (uint32_t, int32_t, int32_t)) \
    FINISH_GL(void, Viewport, (int32_t, int32_t, int32_t, int32_t)) \
    FINISH_GL(void, ReadPixels, (int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, void*)) FINISH_GL(void, Flush, ())
    FINISH_GL_TABLE
#undef FINISH_GL
    bool load(HostGL::Platform& from, void* context) {
        bool all = true;
#define FINISH_GL(ret, name, params) \
        name = reinterpret_cast<ret (*) params>(from.proc(context, "gl" #name)); all = all && name;
        FINISH_GL_TABLE
#undef FINISH_GL
        return all;
    }
};

class FinishingPlatform final : public HostGL::Platform {
public:
    FinishingPlatform(std::shared_ptr<HostGL::Platform> inner, Finish finish, int displayShort, std::function<int()> heldAs, bool coloursLater)
        : inner_(std::move(inner)), finish_(finish), displayShort_(displayShort), heldAs_(std::move(heldAs)),
          coloursLater_(coloursLater && finish.look != Look::None && Finish{finish.look}.colourOnly()) {}

    ~FinishingPlatform() override {
        for (auto& [root, studio] : studios_) if (studio.context) inner_->destroyContext(studio.context);
    }

    const char* name() const override { return inner_->name(); }
    void* proc(void* context, const char* name) override { return inner_->proc(context, name); }
    bool makeCurrent(void* context) override { return inner_->makeCurrent(context); }

    void* createContext(int api, void* share, bool& desktop) override {
        // OpenGL ES 1 has no shaders, and its contexts share nothing with those that have. Without one the engine runs such
        // a game on OpenGL ES 2 (Gles1Emu.cpp), as it does on every newer iPhone.
        if (api == 1) return nullptr;
        void* made = inner_->createContext(api, share, desktop);
        std::lock_guard<std::mutex> lk(mu_);
        if (made) {
            const auto it = share ? group_.find(share) : group_.end();
            group_[made] = it == group_.end() ? Group{++lastGroup_, api} : it->second;
        }
        return made;
    }

    void destroyContext(void* context) override {
        void* studio = nullptr;
        {
            std::lock_guard<std::mutex> work(drawing_);
            std::lock_guard<std::mutex> lk(mu_);
            if (const auto it = group_.find(context); it != group_.end()) {
                const uint32_t group = it->second.id;
                group_.erase(it);
                // The last context of its group takes the finishing one along.
                if (std::none_of(group_.begin(), group_.end(), [&](const auto& g) { return g.second.id == group; }))
                    if (const auto s = studios_.find(group); s != studios_.end()) { studio = s->second.context; studios_.erase(s); }
            }
        }
        if (studio) inner_->destroyContext(studio);
        inner_->destroyContext(context);
    }

    bool drawableStorage(void* context, uint32_t layer, int width, int height, bool& handled) override {
        if (!layer) { handled = false; return true; }
        std::lock_guard<std::mutex> work(drawing_);
        const int factor = finishFactor(width, height, displayShort_);
        // A picture that is large enough already and gets no look: one more copy of it would only cost time, in each frame.
        const bool nothingToDo = factor <= 1 && finish_.look == Look::None;
        Studio* studio = studioFor(context, !nothingToDo);
        if (studio && nothingToDo) {
            if (const auto it = studio->screens.find(layer); it != studio->screens.end()) {   // it was a smaller one before
                studio->unused.push_back(std::move(it->second));
                studio->screens.erase(it);
                // Now: there may never be another picture to finish. If this can't be done here, it waits for one all the same.
                if (inner_->makeCurrent(studio->context)) dropUnused(*studio);
                inner_->makeCurrent(context);
            }
            std::lock_guard<std::mutex> lk(mu_);
            if (Placed& p = placed_[layer]; std::exchange(p.factor, 1) != 1 && p.known) place(layer, p);
        }
        if (!studio || nothingToDo) return inner_->drawableStorage(context, layer, width, height, handled);   // as if this weren't here
        Screen& screen = studio->screens[layer];
        screen.width = width; screen.height = height; screen.factor = factor;
        if (const auto getInteger = reinterpret_cast<void (*)(uint32_t, int32_t*)>(inner_->proc(context, "glGetIntegerv"))) {
            int32_t bound = 0;
            getInteger(kRenderbufferBinding, &bound);
            screen.gameBuffer = uint32_t(bound);
        }
        screen.ready = false;   // made at the next frame, on whichever thread shows it
        handled = false;        // the game's buffer is an ordinary one
        return true;
    }

    bool presentDirect(void* context, uint32_t layer) override {
        std::lock_guard<std::mutex> work(drawing_);
        Studio* studio = studioFor(context, false);
        const auto it = studio ? studio->screens.find(layer) : decltype(studio->screens.find(layer)){};
        if (!studio || it == studio->screens.end()) return inner_->presentDirect(context, layer);
        int32_t bound = 0;
        const auto getInteger = reinterpret_cast<void (*)(uint32_t, int32_t*)>(inner_->proc(context, "glGetIntegerv"));
        const auto flush = reinterpret_cast<void (*)()>(inner_->proc(context, "glFlush"));
        if (!getInteger || !flush) return false;
        getInteger(kRenderbufferBinding, &bound);
        if (!bound) bound = int32_t(it->second.gameBuffer);   // some games let go of it before they show it
        flush();   // else the other context may see the buffer as it was before the last calls
        if (!bound || !inner_->makeCurrent(studio->context)) return false;
        const bool drawn = draw(*studio, layer, it->second, uint32_t(bound));
        const bool shown = drawn && inner_->presentDirect(studio->context, layer);
        if (drawn && !shown) read(*studio, it->second);   // nothing can show it here: for whoever puts the frame together
        inner_->makeCurrent(context);
        return shown;
    }

    bool finished(uint32_t layer, int& width, int& height, std::vector<uint8_t>& rgba) override {
        std::lock_guard<std::mutex> work(drawing_);
        for (auto& [group, studio] : studios_)
            if (const auto it = studio.screens.find(layer); it != studio.screens.end() && !it->second.read.empty()) {
                width = it->second.width * it->second.factor;
                height = it->second.height * it->second.factor;
                rgba = std::exchange(it->second.read, {});
                return true;
            }
        return false;
    }

    void layerGeometry(uint32_t layer, const float unit[6]) override {
        std::lock_guard<std::mutex> lk(mu_);
        Placed& p = placed_[layer];
        std::copy_n(unit, 6, p.unit);
        p.known = true;
        place(layer, p);
    }

    void releaseLayer(uint32_t layer) override {
        {
            std::lock_guard<std::mutex> work(drawing_);
            // What it had stays with its context until that goes: the thread that lets go of a layer has another one.
            for (auto& [group, studio] : studios_)
                if (const auto it = studio.screens.find(layer); it != studio.screens.end()) {
                    studio.unused.push_back(std::move(it->second));
                    studio.screens.erase(it);
                }
            std::lock_guard<std::mutex> lk(mu_);
            placed_.erase(layer);
        }
        inner_->releaseLayer(layer);
    }

private:
    // One drawable of the game's, and the larger one that is shown for it.
    struct Screen {
        int width = 0, height = 0, factor = 1;
        bool ready = false;
        uint32_t gameBuffer = 0;   // the game's own; the others belong to the finishing context
        uint32_t gameTexture = 0, largeTexture = 0, largeFbo = 0, screenFbo = 0, screenBuffer = 0;
        std::vector<uint8_t> read;
    };
    // The finishing context of a group of the game's contexts.
    struct Studio {
        void* context = nullptr;
        Gl gl;
        bool ownNames = true;
        uint32_t enlarge = 0, look = 0, plain = 0, corners = 0, readFbo = 0;   // `plain`: as `look`, without the colours
        int32_t enlargeTexel = -1, enlargeRatio = -1, lookPixel = -1, lookPeriod = -1, lookReach = -1, lookUp = -1, plainPixel = -1;
        std::unordered_map<uint32_t, Screen> screens;
        std::vector<Screen> unused;
    };
    struct Group { uint32_t id = 0; int api = 2; };
    struct Placed { float unit[6] = {1, 0, 0, 1, 0, 0}; bool known = false; int factor = 1; };

    Studio* studioFor(void* context, bool make) {
        std::lock_guard<std::mutex> lk(mu_);
        const auto g = group_.find(context);
        if (g == group_.end()) return nullptr;
        if (const auto it = studios_.find(g->second.id); it != studios_.end()) return it->second.context ? &it->second : nullptr;
        if (!make) return nullptr;
        if (!ownNames_) {
            ownNames_ = takesOwnNames(g->second.api);
            inner_->makeCurrent(context);
        }
        Studio& s = studios_[g->second.id];
        s.ownNames = *ownNames_;
        bool desktop = false;
        s.context = inner_->createContext(g->second.api, context, desktop);   // contexts of one kind can share, on every system
        if (!s.context) return nullptr;
        // Now, while the game's own buffer can still go to the screen instead: a look isn't worth a black picture.
        const bool ready = inner_->makeCurrent(s.context) && prepare(s);
        inner_->makeCurrent(context);
        if (ready) return &s;
        inner_->destroyContext(s.context);
        s.context = nullptr;
        return nullptr;
    }

    uint32_t program(const Gl& gl, const std::string& fragment) {
        static const char* kVertex = "attribute vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n";
        const char* sources[] = {kVertex, fragment.c_str()};
        const uint32_t made = gl.CreateProgram();
        for (int i = 0; i < 2; ++i) {
            const uint32_t shader = gl.CreateShader(i ? 0x8B30 : 0x8B31);
            gl.ShaderSource(shader, 1, &sources[i], nullptr);
            gl.CompileShader(shader);
            gl.AttachShader(made, shader);
        }
        gl.BindAttribLocation(made, 0, "corner");
        gl.LinkProgram(made);
        int32_t ok = 0;
        gl.GetProgramiv(made, 0x8B82, &ok);
        return ok ? made : 0;
    }

    bool prepare(Studio& s) {
        const Gl& gl = s.gl;
        if (!s.gl.load(*inner_, s.context)) return false;
        if (finish_.sharp && !(s.enlarge = program(gl, enlargeShader()))) return false;
        if (!(s.look = program(gl, lookShader(finish_)))) return false;
        if (coloursLater_ && finish_.sharp) {
            if (!(s.plain = program(gl, lookShader({Look::None, true})))) return false;
            s.plainPixel = gl.GetUniformLocation(s.plain, "pixel");
        }
        if (s.enlarge) {
            s.enlargeTexel = gl.GetUniformLocation(s.enlarge, "texel");
            s.enlargeRatio = gl.GetUniformLocation(s.enlarge, "ratio");
        }
        s.lookPixel = gl.GetUniformLocation(s.look, "pixel");
        s.lookPeriod = gl.GetUniformLocation(s.look, "period");
        s.lookReach = gl.GetUniformLocation(s.look, "reach");
        s.lookUp = gl.GetUniformLocation(s.look, "up");
        gl.GenFramebuffers(1, &s.readFbo);
        // One triangle that covers everything.
        static const float kCorners[] = {-1, -1, 3, -1, -1, 3};
        s.corners = named(s, gl.GenBuffers);
        gl.BindBuffer(kArrayBuffer, s.corners);
        gl.BufferData(kArrayBuffer, sizeof kCorners, kCorners, 0x88E4);
        gl.VertexAttribPointer(0, 2, 0x1406, 0, 0, nullptr);
        gl.EnableVertexAttribArray(0);
        return true;
    }

    // Does this driver take names that it didn't give, and still give a game small ones? Some go on from the highest name in
    // use, and there are games that keep a texture's name in 16 bits. Tried in a context that shares nothing with the game.
    bool takesOwnNames(int api) {
        bool desktop = false;
        Studio s;
        s.context = inner_->createContext(api, nullptr, desktop);
        if (!s.context) return false;
        bool takes = false;
        if (inner_->makeCurrent(s.context) && s.gl.load(*inner_, s.context)) {
            const Gl& gl = s.gl;
            uint32_t own = 0, given[3] = {};
            texture(s, own, 4, 4);
            gl.GenFramebuffers(1, &s.readFbo);
            gl.BindFramebuffer(kFramebuffer, s.readFbo);
            gl.FramebufferTexture2D(kFramebuffer, kColor0, kTexture2D, own, 0);
            takes = gl.CheckFramebufferStatus(kFramebuffer) == kComplete;
            gl.BindRenderbuffer(kRenderbuffer, own);
            gl.RenderbufferStorage(kRenderbuffer, kRgba8, 4, 4);
            gl.BindBuffer(kArrayBuffer, own);
            gl.BufferData(kArrayBuffer, 4, "own", 0x88E4);
            gl.GenTextures(1, &given[0]);
            gl.GenRenderbuffers(1, &given[1]);
            gl.GenBuffers(1, &given[2]);
            for (const uint32_t name : given) takes = takes && name && name < 0x10000;
        }
        inner_->makeCurrent(nullptr);
        inner_->destroyContext(s.context);
        return takes;
    }

    // Textures, renderbuffers and buffers are shared with the game's contexts, and OpenGL ES lets a game use any number for
    // one without asking (Quake and its children count for themselves). Ours are far from where anyone would count.
    static uint32_t named(const Studio& s, void (*gen)(int32_t, uint32_t*)) {
        static std::atomic<uint32_t> last{0x48564D00};
        uint32_t name = 0;
        if (s.ownNames) name = ++last;
        else gen(1, &name);
        return name;
    }

    static void texture(const Studio& s, uint32_t& name, int width, int height) {
        const Gl& gl = s.gl;
        if (!name) name = named(s, gl.GenTextures);
        gl.BindTexture(kTexture2D, name);
        gl.TexParameteri(kTexture2D, 0x2801, 0x2601);   // linear
        gl.TexParameteri(kTexture2D, 0x2800, 0x2601);
        gl.TexParameteri(kTexture2D, 0x2802, 0x812F);   // the edge goes on
        gl.TexParameteri(kTexture2D, 0x2803, 0x812F);
        gl.TexImage2D(kTexture2D, 0, int32_t(kRgba), width, height, 0, kRgba, kUnsignedByte, nullptr);
    }

    static void drop(const Gl& gl, Screen& s) {
        if (s.gameTexture) gl.DeleteTextures(1, &s.gameTexture);
        if (s.largeTexture) gl.DeleteTextures(1, &s.largeTexture);
        if (s.largeFbo) gl.DeleteFramebuffers(1, &s.largeFbo);
        if (s.screenFbo) gl.DeleteFramebuffers(1, &s.screenFbo);
        if (s.screenBuffer) gl.DeleteRenderbuffers(1, &s.screenBuffer);
        s.gameTexture = s.largeTexture = s.largeFbo = s.screenFbo = s.screenBuffer = 0;
        s.ready = false;
    }

    static void dropUnused(Studio& studio) {
        for (Screen& old : studio.unused) drop(studio.gl, old);
        studio.unused.clear();
    }

    bool prepare(Studio& studio, uint32_t layer, Screen& s) {
        if (s.ready) return true;
        const Gl& gl = studio.gl;
        drop(gl, s);
        const int w = s.width * s.factor, h = s.height * s.factor;
        if (w <= 0 || h <= 0) return false;
        texture(studio, s.gameTexture, s.width, s.height);
        if (studio.enlarge && s.factor > 1) {
            texture(studio, s.largeTexture, w, h);
            gl.GenFramebuffers(1, &s.largeFbo);
            gl.BindFramebuffer(kFramebuffer, s.largeFbo);
            gl.FramebufferTexture2D(kFramebuffer, kColor0, kTexture2D, s.largeTexture, 0);
            if (gl.CheckFramebufferStatus(kFramebuffer) != kComplete) {   // no room for it: enlarged as without "Sharper 2D"
                gl.DeleteFramebuffers(1, &s.largeFbo);
                gl.DeleteTextures(1, &s.largeTexture);
                s.largeFbo = s.largeTexture = 0;
            }
        }
        s.screenBuffer = named(studio, gl.GenRenderbuffers);
        gl.BindRenderbuffer(kRenderbuffer, s.screenBuffer);
        bool handled = false;
        const bool ok = inner_->drawableStorage(studio.context, layer, w, h, handled);
        if (!handled) gl.RenderbufferStorage(kRenderbuffer, kRgba8, w, h);
        else if (!ok) return false;
        gl.GenFramebuffers(1, &s.screenFbo);
        gl.BindFramebuffer(kFramebuffer, s.screenFbo);
        gl.FramebufferRenderbuffer(kFramebuffer, kColor0, kRenderbuffer, s.screenBuffer);
        if (gl.CheckFramebufferStatus(kFramebuffer) != kComplete) return false;
        std::lock_guard<std::mutex> lk(mu_);
        Placed& p = placed_[layer];
        p.factor = s.factor;
        if (p.known) place(layer, p);   // the screen's layer may be a new one, which was never told where it is
        return s.ready = true;
    }

    // The same place, in the pixels of the larger picture. Under mu_.
    void place(uint32_t layer, const Placed& p) {
        float unit[6];
        for (int i = 0; i < 6; ++i) unit[i] = i < 4 ? p.unit[i] / float(p.factor) : p.unit[i];
        inner_->layerGeometry(layer, unit);
    }

    bool draw(Studio& studio, uint32_t layer, Screen& s, uint32_t gameBuffer) {
        const Gl& gl = studio.gl;
        dropUnused(studio);
        if (!prepare(studio, layer, s)) return false;
        const int w = s.width * s.factor, h = s.height * s.factor;

        gl.BindFramebuffer(kFramebuffer, studio.readFbo);
        gl.FramebufferRenderbuffer(kFramebuffer, kColor0, kRenderbuffer, gameBuffer);
        if (gl.CheckFramebufferStatus(kFramebuffer) != kComplete) return false;
        gl.BindTexture(kTexture2D, s.gameTexture);
        gl.CopyTexSubImage2D(kTexture2D, 0, 0, 0, 0, 0, s.width, s.height);

        gl.Viewport(0, 0, w, h);
        if (s.largeTexture) {
            gl.BindFramebuffer(kFramebuffer, s.largeFbo);
            gl.UseProgram(studio.enlarge);
            gl.Uniform2f(studio.enlargeTexel, 1 / float(s.width), 1 / float(s.height));
            gl.Uniform2f(studio.enlargeRatio, 1 / float(s.factor), 1 / float(s.factor));
            gl.DrawArrays(4, 0, 3);
            gl.BindTexture(kTexture2D, s.largeTexture);
        }
        gl.BindFramebuffer(kFramebuffer, s.screenFbo);
        gl.UseProgram(studio.look);
        const FinishNumbers n = finishNumbers(w, h);
        float unit[6] = {1, 0, 0, 1, 0, 0};
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (const auto it = placed_.find(layer); it != placed_.end()) std::copy_n(it->second.unit, 6, unit);   // the size doesn't matter here
        }
        constexpr float kUp[4][2] = {{0, 1}, {1, 0}, {0, -1}, {-1, 0}};   // y goes up here
        const float* up = kUp[upFor(unit, heldAs_ ? heldAs_() : 1)];
        gl.Uniform2f(studio.lookPixel, 1 / float(w), 1 / float(h));
        if (studio.lookPeriod >= 0) gl.Uniform1f(studio.lookPeriod, n.period);
        if (studio.lookReach >= 0) gl.Uniform1f(studio.lookReach, n.reach);
        if (studio.lookUp >= 0) gl.Uniform2f(studio.lookUp, up[0], up[1]);
        gl.DrawArrays(4, 0, 3);
        gl.BindRenderbuffer(kRenderbuffer, s.screenBuffer);   // what presentDirect shows
        return true;
    }

    void read(Studio& studio, Screen& s) {
        if (coloursLater_ && !studio.plain) return;   // the game's own picture will do
        const Gl& gl = studio.gl;
        const int w = s.width * s.factor, h = s.height * s.factor;
        gl.BindFramebuffer(kFramebuffer, s.screenFbo);
        if (studio.plain) {   // the last step once more, without the colours
            gl.Viewport(0, 0, w, h);
            gl.BindTexture(kTexture2D, s.largeTexture ? s.largeTexture : s.gameTexture);
            gl.UseProgram(studio.plain);
            gl.Uniform2f(studio.plainPixel, 1 / float(w), 1 / float(h));
            gl.DrawArrays(4, 0, 3);
        }
        s.read.resize(size_t(w) * size_t(h) * 4);
        gl.ReadPixels(0, 0, w, h, kRgba, kUnsignedByte, s.read.data());
    }

    const std::shared_ptr<HostGL::Platform> inner_;
    const Finish finish_;
    const int displayShort_;
    const std::function<int()> heldAs_;
    const bool coloursLater_;
    std::mutex drawing_;   // one frame at a time; taken before mu_
    std::mutex mu_;        // group_, placed_ and the list of studios
    std::unordered_map<void*, Group> group_;
    uint32_t lastGroup_ = 0;
    std::unordered_map<uint32_t, Studio> studios_;
    std::optional<bool> ownNames_;   // asked once: it is the same driver for all
    std::unordered_map<uint32_t, Placed> placed_;
};

} // namespace

std::shared_ptr<HostGL::Platform> finishingPlatform(std::shared_ptr<HostGL::Platform> inner, Finish finish, int displayShort, std::function<int()> heldAs, bool coloursLater) {
    if (!inner || !finish.any()) return inner;
    return std::make_shared<FinishingPlatform>(std::move(inner), finish, displayShort, std::move(heldAs), coloursLater);
}

} // namespace Hydrogen::Runtime
