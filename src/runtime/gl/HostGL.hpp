// HydrogenVM — OpenGL ES on the host GPU.
//
// With a HostGL::Platform in ProcessConfig::hostGL, the guest's GLES 1.1 / 2.0
// calls are forwarded to a real driver instead of the software rasterizer:
// OpenGLES.framework on iOS (the platform object lives in the app shell),
// Mesa EGL on Linux (HostGLEgl.cpp; used by tests and the desktop CLI).
//
// What stays in the emulator:
//   * EAGLContext / EAGLSharegroup / CAEAGLLayer (OpenGLES.cpp) — each guest
//     context gets one host context, created in the guest sharegroup's share
//     group and made current on the same host thread as the guest thread;
//   * guest-memory translation: client-side arrays, texture data, shader
//     source arrays, mapped buffers and sync objects;
//   * the drawable: the renderbuffer bound with renderbufferStorage:fromDrawable:
//     gets platform storage, and presentRenderbuffer: either presents it
//     directly (iOS, CAEAGLLayer) or reads it back for the software compositor.
//
// Nothing here compiles shaders or rasterizes: the driver does.
#pragma once
#include "runtime/gl/Picture.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Hydrogen::Runtime {
class Process;
struct Ctx;
namespace ObjC { class Runtime; }
}

namespace Hydrogen::Runtime::HostGL {

// Keeps GL presents from outrunning the display. Apple's driver blocks a game that presents
// faster than the screen refreshes; a game that renders in a tight loop (Angry Birds) would
// otherwise spin at thousands of frames a second.
//
// The limit is a schedule of deadlines, not a gap measured from when the last present returned:
// a sleep always overshoots a little, and measuring from the overshoot made every paced frame
// slightly longer than a display frame. A game driven by the 60 Hz frame loop then fell behind
// it, skipped a slot every few frames, and ran at 50-55 fps with nothing to do. The period is a
// little under a display frame, so a game already paced at 60 Hz reaches each deadline late and
// is never held.
struct PresentPacer {
    static constexpr int64_t kPeriodNs = 16'500'000;
    int64_t dueNs = 0;   // earliest time of the next present; 0 before the first
    // Called at each present with the current time. Returns the time to sleep until, or 0 to
    // present at once.
    // A present up to this much early goes ahead (frames from a 60 Hz timer arrive a little
    // early or late); the schedule still advances by one period, so the average rate holds.
    static constexpr int64_t kEarlyNs = 2'000'000;
    int64_t next(int64_t nowNs) {
        if (dueNs && nowNs < dueNs) {
            const int64_t until = dueNs;
            dueNs += kPeriodNs;
            return nowNs < until - kEarlyNs ? until : 0;
        }
        dueNs = nowNs + kPeriodNs;
        return 0;
    }
};


class Platform {
public:
    virtual ~Platform() = default;
    virtual const char* name() const = 0;

    // Create a host context for guest API `api` (1 = ES 1.1, 2 = ES 2.0, 3 = ES 3.0)
    // sharing objects with `share` (another context from this platform, or null).
    // `desktopFixedFunction` is set when an ES 1.1 guest runs on a desktop GL
    // compatibility context (Linux Mesa builds without ES 1.1): the backend then
    // maps the few ES-only entry points (glOrthof, glFrustumf, OES suffixes).
    virtual void* createContext(int api, void* share, bool& desktopFixedFunction) = 0;
    virtual void destroyContext(void* ctx) = 0;
    // Make `ctx` current on the calling thread (null: release the current one).
    virtual bool makeCurrent(void* ctx) = 0;
    virtual void* proc(void* ctx, const char* name) = 0;

    // Give the currently bound GL_RENDERBUFFER storage for the drawable `layer`
    // (an opaque key for the guest CAEAGLLayer) of `width` x `height` pixels.
    // The default allocates plain RGBA8 storage.
    virtual bool drawableStorage(void* ctx, uint32_t layer, int width, int height, bool& handled) {
        handled = false;
        return false;
    }
    // Present the currently bound renderbuffer of `layer` directly (e.g. EAGL
    // presentRenderbuffer: on a host CAEAGLLayer). Return false to have the
    // backend read the pixels back for the software compositor instead.
    virtual bool presentDirect(void* ctx, uint32_t layer) { return false; }
    // After presentDirect returned false: the frame as it should be shown, if that isn't what the game drew
    // (Finish.hpp). Bottom row first.
    virtual bool finished(uint32_t layer, int& width, int& height, std::vector<uint8_t>& rgba) { return false; }
    // The guest layer went away.
    virtual void releaseLayer(uint32_t layer) {}
    // Where the directly presented drawable of `layer` sits on the guest screen:
    // `unit` (a, b, c, d, tx, ty, as CGAffineTransform) maps a point of the
    // drawable, in pixels from its top-left corner, to the guest screen scaled
    // to 0...1 on both axes (portrait, top-left origin). Sent when it changes.
    virtual void layerGeometry(uint32_t layer, const float unit[6]) {}
};

// Linux / any EGL with Mesa: surfaceless display, ES 2/3 contexts, and a desktop
// GL compatibility context for ES 1.1 when the driver has no ES 1.1. Null when
// libEGL can't be loaded or initialized.
std::shared_ptr<Platform> createEglPlatform(std::string* why = nullptr);
// The part of a CAEAGLLayer's drawable the game's viewports have covered, as fractions of the drawable
// with a top-left origin {x0, y0, x1, y1}. False before the game set a viewport on it.
bool drawableUsedRect(Process& p, uint32_t layer, float out[4]);
// After renderbufferStorage:fromDrawable: with higher resolution, depth/stencil textures beside the
// drawable follow its size (needs the guest call's context; renderbuffers follow inside the storage call).
void afterDrawableStorage(Ctx& x);

// --- used by OpenGLES.cpp -------------------------------------------------

bool enabled(Process& p);
// Called from the EAGLContext methods when enabled().
void* contextCreate(Process& p, uint32_t guestContext, int api, uint32_t guestSharegroup);
void contextDestroy(Process& p, uint32_t guestContext);
void contextMakeCurrent(Process& p, uint32_t guestContext);   // 0: none
// True when this guest EAGLContext has a host context (false: it renders in software).
bool isHostContext(Process& p, uint32_t guestContext);
// `keeps`: the game counts on its last picture still being there after it was shown (kEAGLDrawablePropertyRetainedBacking).
bool renderbufferStorageFromDrawable(Process& p, uint32_t guestContext, uint32_t layer, int width, int height, bool keeps = false);
// Presents the bound renderbuffer. When the platform can't present directly,
// fills `rgbaBottomLeft` (straight RGBA, GL row order) and returns true.
bool presentRenderbuffer(Process& p, uint32_t guestContext, uint32_t& layer, int& width, int& height,
                         std::vector<uint8_t>& rgbaBottomLeft, bool& direct);
void layerGone(Process& p, uint32_t layer);
// A frame that is presented directly never comes back from the graphics chip. `keepNextFrame` asks for a copy of the next
// one, and `takeKeptFrame` gives it away once it is there, with its place on the screen (see layerGeometry).
void keepNextFrame(Process& p);
bool takeKeptFrame(Process& p, Pixels& frame, float unit[6]);
// From the compositor, for a layer presented by the host: `toDevice` (a, b, c, d,
// tx, ty) maps the layer's bounds coordinates (points) to the composited surface
// of surfaceW x surfaceH pixels.
void layerPlaced(Process& p, uint32_t layer, const float toDevice[6], float boundsX, float boundsY, float boundsW,
                 float boundsH, int surfaceW, int surfaceH);

// The guest EAGLSharegroup is gone: release the implicit per-thread worker contexts made for it.
// A worker context that a still-running thread may have current is retired (never freed while that
// thread can dereference it) and its native context is destroyed by the owning thread or at teardown.
void sharegroupDestroy(Process& p, uint32_t guestSharegroup);

// A guest thread is ending: its context isn't current there any more, and a retired worker context is released.
void threadExit(Process& p);
// The game is over, and none of its threads runs any more. Hardly any game destroys its contexts at the end, since iOS
// takes everything back from an app that is gone. HydrogenVM lives on, and would keep all the pictures of every game played.
void processEnd(Process& p);
// How many times its own size the picture on the screen is drawn in ("higher resolution"). 0: there is none yet.
int drawnScale(Process& p);

struct CompressedTextureSupport {
    bool native;
    bool unpackSubimage;
    bool pixelUnpackBuffer;
};

// Exact format and unpack capabilities of the current driver. Empty for software GL.
int currentApi(Ctx& x);   // of the thread's context: 1, 2 or 3 for OpenGL ES 1.1, 2.0 and 3.0; 0 without one
std::optional<CompressedTextureSupport> compressedTextureSupport(Ctx& x, uint32_t format);

// Registers the forwarded `_gl*` symbols (overriding the software ones).
void registerFunctions(Process& p);

} // namespace Hydrogen::Runtime::HostGL
