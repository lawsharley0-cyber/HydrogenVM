// HydrogenVM — OpenGL ES forwarded to the host GPU. See HostGL.hpp.
#include "runtime/gl/HostGL.hpp"
#include "runtime/gl/MobileShaderSource.hpp"
#include "runtime/gl/Glitch.hpp"
#include "runtime/gl/PictureCatcher.hpp"
#include "runtime/gl/ScreenEffect.hpp"
#include "runtime/gl/HostGLInternal.hpp"
#include "runtime/MemoryDiagnostics.hpp"
#include "runtime/Process.hpp"
#include "runtime/Support.hpp"
#include "runtime/gl/Finish.hpp"
#include "runtime/graphics/Pvrtc.hpp"
#include "runtime/uikit/UIKit.hpp"
#include <algorithm>
#include <vector>
#include <cmath>
#include <chrono>
#include <thread>
#include <cstring>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace Hydrogen::Runtime::HostGL {
namespace {

// GL enums used here (the guest's GLES headers use the same values).
constexpr uint32_t kArrayBufferBinding = 0x8894, kElementArrayBufferBinding = 0x8895;
constexpr uint32_t kRenderbuffer = 0x8D41, kRenderbufferBinding = 0x8CA7;
constexpr uint32_t kFramebuffer = 0x8D40, kFramebufferBinding = 0x8CA6;
constexpr uint32_t kReadFramebuffer = 0x8CA8, kDrawFramebuffer = 0x8CA9;
constexpr uint32_t kReadFramebufferBinding = 0x8CAA, kDrawFramebufferBinding = 0x8CA6;
constexpr uint32_t kColorAttachment0 = 0x8CE0, kRgba8 = 0x8058, kRgba = 0x1908, kBgra = 0x80E1;
constexpr uint32_t kHalfFloatOes = 0x8D61, kHalfFloat = 0x140B;
constexpr uint32_t kUnsignedByte = 0x1401, kPackAlignment = 0x0D05;
constexpr uint32_t kRenderbufferWidth = 0x8D42, kRenderbufferHeight = 0x8D43;
constexpr uint32_t kFbAttachmentObjectType = 0x8CD0, kFbAttachmentObjectName = 0x8CD1;
constexpr uint32_t kColorBufferBit = 0x4000, kNearest = 0x2600;
constexpr uint32_t kNumCompressedTextureFormats = 0x86A2, kCompressedTextureFormats = 0x86A3;
constexpr uint32_t kImplementationColorReadType = 0x8B9A;
constexpr uint32_t kImplementationColorReadFormat = 0x8B9B;
constexpr uint32_t kMaxTextureSize = 0x0D33;
constexpr uint32_t kVertexArrayPointer = 0x808E, kNormalArrayPointer = 0x808F, kColorArrayPointer = 0x8090,
                   kTexCoordArrayPointer = 0x8092, kPointSizeArrayPointer = 0x898C;
constexpr uint32_t kBufferMapPointer = 0x88BD;
constexpr uint32_t kMapWriteBit = 0x0002, kMapReadBit = 0x0001, kMapFlushExplicitBit = 0x0010;
constexpr uint32_t kBufferSize = 0x8764;
// PVRTC (GL_IMG_texture_compression_pvrtc).
constexpr uint32_t kPvrtcRgb4 = 0x8C00, kPvrtcRgb2 = 0x8C01, kPvrtcRgba4 = 0x8C02, kPvrtcRgba2 = 0x8C03;

} // namespace

namespace {

struct Drawable {
    uint32_t layer = 0;
    int width = 0, height = 0;   // host pixels (scale times what the game is told)
    int scale = 1;               // ProcessConfig::resolutionScale applied to this drawable
    // The part of the drawable the game's viewports have covered (host pixels, GL's bottom-left
    // origin; x1 < 0 = none yet). A game made for a 480-point screen in a taller view draws only
    // there ("Fill the screen", UIKit's compositor reads it with drawableUsedRect).
    int used[4] = {0, 0, -1, -1};
    const HostContext* presentedBy = nullptr;   // the last one, only to compare
    bool keeps = false;          // see renderbufferStorageFromDrawable()
};
struct Placement { float unit[6] = {}; };

struct State {
    explicit State(Process&) {}
    // Process addresses can be reused across relaunches. Cached TLS contexts
    // therefore need an independent owner-lifetime identity.
    std::shared_ptr<char> lifetime = std::make_shared<char>();
    std::mutex mu;
    std::shared_ptr<Platform> platform;
    // Higher resolution (ProcessConfig::resolutionScale): renderbuffers stored at `factor` times
    // the size the game asked for, keyed by (guest sharegroup, name): the drawable's colour
    // buffer, depth/stencil buffers attached next to it and multisample buffers of its size.
    std::unordered_map<uint64_t, int> scaledRbs;
    // With higher resolution: how each 2D texture was made at level 0 (the game's size and formats),
    // so a depth or stencil texture beside the drawable can be made again at its size.
    // `blank`: nothing was put into it, and nothing draws into it.
    struct TexInfo { int32_t w = 0, h = 0, internalFormat = 0; uint32_t format = 0, type = 0; int scale = 1; bool blank = false; };
    std::unordered_map<uint64_t, TexInfo> textures;
    bool texturesGrew = false;   // one of them at least: until then no framebuffer has to be asked for its texture
    std::unordered_map<uint32_t, std::unique_ptr<HostContext>> contexts;          // guest EAGLContext -> host
    std::unordered_map<uint64_t, std::unique_ptr<HostContext>> workers;           // (thread, sharegroup) -> implicit
    uint64_t nextRetireId = 1;
    std::vector<std::unique_ptr<HostContext>> retiredWorkers;                      // destroyed sharegroups; kept alive for tls.ctx users
    std::unordered_map<uint32_t, HostContext*> shareRoot;                          // guest sharegroup -> first host ctx
    std::unordered_map<uint64_t, Drawable> drawables;                              // (sharegroup << 32 | rb) -> drawable
    std::unordered_map<uint32_t, void*> syncs;                                     // guest handle -> GLsync
    uint32_t nextSync = 1;
    std::set<std::string> missingLogged;
    uint32_t lastGuestContext = 0;
    std::unordered_map<std::string, uint32_t> strings;
    std::unordered_map<uint32_t, Placement> placed;                                // guest layer -> last geometry sent
    std::atomic<int> presents{0};                                                  // direct presents so far
    uint64_t drawsAtPresent = 0;                                                   // glTrace: perf().glDraws at the last present
    std::atomic<bool> toldReadback{false};
    std::atomic<bool> keepFrame{false};                                            // keepNextFrame
    Pixels kept;                                                                   // and what came of it
    float keptUnit[6] = {};
    PresentPacer pacer;                                                            // keeps presents at the display rate, in the game's time
    std::map<uint32_t, int64_t> shownNs;                                           // layer -> the phone's time of its last direct present
};

State& S(Process& p) { return p.service<State>(); }

struct Tls {
    Process* proc = nullptr;
    HostContext* ctx = nullptr;
    bool software = false;   // the guest made a software-rendered context current on this thread
    std::weak_ptr<char> lifetime;
};
thread_local Tls tls;

void discardExpiredBinding() {
    if (tls.proc && tls.lifetime.expired()) tls = {};
}

uint64_t key2(uint32_t a, uint32_t b) { return (uint64_t(a) << 32) | b; }

const char* stripSuffix(const char* name, std::string& buf) {
    static const char* kSuffixes[] = {"OES", "EXT", "APPLE", "ANGLE", "NV"};
    const size_t n = std::strlen(name);
    for (const char* s : kSuffixes) {
        const size_t k = std::strlen(s);
        if (n > k && std::strcmp(name + n - k, s) == 0) {
            buf.assign(name, n - k);
            return buf.c_str();
        }
    }
    return nullptr;
}

void* resolve(Platform& pf, void* handle, const char* name, bool desktop) {
    std::string buf;
    const char* stripped = stripSuffix(name, buf);
    // GLVND hands out dispatch stubs for any name, so the order matters: a
    // desktop context only implements the core spellings.
    if (desktop && stripped) {
        if (void* f = pf.proc(handle, stripped)) return f;
        return pf.proc(handle, name);
    }
    if (void* f = pf.proc(handle, name)) return f;
    return stripped ? pf.proc(handle, stripped) : nullptr;
}

void loadFns(Platform& pf, HostContext& hc) {
#define HOSTGL_FN(name, ret, params) hc.fn.name = reinterpret_cast<ret(*) params>(resolve(pf, hc.handle, #name, hc.desktop));
#define HOSTGL_TABLE
#include "runtime/gl/HostGLTable.inc"
#undef HOSTGL_TABLE
#undef HOSTGL_FN
    // Apple extension -> ES 3.0 / desktop core spellings when the driver lacks them.
    if (!hc.fn.glDiscardFramebufferEXT) hc.fn.glDiscardFramebufferEXT = hc.fn.glInvalidateFramebuffer;
    auto alias = [&](auto& dst, const char* name) {
        if (!dst) dst = reinterpret_cast<std::remove_reference_t<decltype(dst)>>(pf.proc(hc.handle, name));
    };
    alias(hc.fn.glRenderbufferStorageMultisampleAPPLE, "glRenderbufferStorageMultisample");
    alias(hc.fn.glTexStorage2DEXT, "glTexStorage2D");
    alias(hc.fn.glDrawArraysInstancedEXT, "glDrawArraysInstanced");
    alias(hc.fn.glDrawElementsInstancedEXT, "glDrawElementsInstanced");
    alias(hc.fn.glVertexAttribDivisorEXT, "glVertexAttribDivisor");
    alias(hc.fn.glMapBufferRangeEXT, "glMapBufferRange");
    alias(hc.fn.glFlushMappedBufferRangeEXT, "glFlushMappedBufferRange");
    if (hc.desktop) {
        hc.fn.glOrtho = reinterpret_cast<decltype(hc.fn.glOrtho)>(pf.proc(hc.handle, "glOrtho"));
        hc.fn.glFrustum = reinterpret_cast<decltype(hc.fn.glFrustum)>(pf.proc(hc.handle, "glFrustum"));
        hc.fn.glClipPlane = reinterpret_cast<decltype(hc.fn.glClipPlane)>(pf.proc(hc.handle, "glClipPlane"));
        hc.fn.glGetClipPlane = reinterpret_cast<decltype(hc.fn.glGetClipPlane)>(pf.proc(hc.handle, "glGetClipPlane"));
        // ES-only entry points have no implementation on a desktop context.
        hc.fn.glPointSizePointerOES = nullptr;
        hc.fn.glDrawTexfOES = nullptr; hc.fn.glDrawTexiOES = nullptr; hc.fn.glDrawTexsOES = nullptr; hc.fn.glDrawTexxOES = nullptr;
        hc.fn.glOrthof = nullptr; hc.fn.glFrustumf = nullptr; hc.fn.glClipPlanef = nullptr; hc.fn.glGetClipPlanef = nullptr;
    }
    alias(hc.fn.glFenceSync, "glFenceSync");
    alias(hc.fn.glIsSync, "glIsSync");
    alias(hc.fn.glDeleteSync, "glDeleteSync");
    alias(hc.fn.glClientWaitSync, "glClientWaitSync");
    alias(hc.fn.glWaitSync, "glWaitSync");
    alias(hc.fn.glGetSynciv, "glGetSynciv");
    if (hc.fn.glFenceSyncAPPLE) {
        hc.fn.glFenceSync = hc.fn.glFenceSyncAPPLE;
        hc.fn.glIsSync = hc.fn.glIsSyncAPPLE;
        hc.fn.glDeleteSync = hc.fn.glDeleteSyncAPPLE;
        hc.fn.glClientWaitSync = hc.fn.glClientWaitSyncAPPLE;
        hc.fn.glWaitSync = hc.fn.glWaitSyncAPPLE;
        hc.fn.glGetSynciv = reinterpret_cast<decltype(hc.fn.glGetSynciv)>(hc.fn.glGetSyncivAPPLE);
    }
}

std::unique_ptr<HostContext> makeContext(Process& p, int api, uint32_t guestContext, uint32_t sharegroup, bool worker);

// iOS lets one EAGLContext be current on several threads (the app serializes
// its use; loader threads do this). EGL refuses a context that is current on
// another thread, and the calls on this thread would then go nowhere. In that
// case this thread gets its own context in the same share group (textures,
// buffers and programs are shared; framebuffers and vertex arrays are not).
HostContext* threadClone(Process& p, HostContext* hc) {
    State& st = S(p);
    const uint64_t k = key2(p.currentThread().id, hc->guestSharegroup);
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = st.workers.find(k);
        if (it != st.workers.end()) return it->second.get();
    }
    auto made = makeContext(p, hc->api, hc->guestContext, hc->guestSharegroup, true);
    if (!made) return nullptr;
    p.log(LogLevel::Info, "GPU: thread " + std::to_string(p.currentThread().id) +
                              " made a context current that is in use on another thread; gave it a shared context");
    HostContext* raw = made.get();
    std::lock_guard<std::mutex> lk(st.mu);
    st.workers[k] = std::move(made);
    return raw;
}

// The calling thread's current context belongs to a sharegroup that was destroyed: unbind it, destroy its
// native context and drop the retired object. Only the owning thread has it in tls.ctx, so this is safe.
void releaseRetiredCurrent(Process& p) {
    if (tls.proc != &p || !tls.ctx || !tls.ctx->retired.load(std::memory_order_acquire)) return;
    State& st = S(p);
    HostContext* gone = tls.ctx;
    tls.ctx = nullptr;
    std::lock_guard<std::mutex> lk(st.mu);
    st.platform->makeCurrent(nullptr);
    if (gone->handle) { st.platform->destroyContext(gone->handle); gone->handle = nullptr; }
    st.retiredWorkers.erase(std::remove_if(st.retiredWorkers.begin(), st.retiredWorkers.end(),
                                           [gone](const std::unique_ptr<HostContext>& c) { return c.get() == gone; }),
                            st.retiredWorkers.end());
}

void bind(Process& p, HostContext* hc) {
    State& st = S(p);
    discardExpiredBinding();
    releaseRetiredCurrent(p);   // never overwrite tls.ctx while it still points at a retired worker
    HostContext* root = hc;
    if (hc && !st.platform->makeCurrent(hc->handle) && !hc->implicitWorker) {
        if (HostContext* clone = threadClone(p, hc); clone && st.platform->makeCurrent(clone->handle)) hc = clone;
    } else if (!hc && st.platform) {
        st.platform->makeCurrent(nullptr);
    }
    
    if (hc && hc->implicitWorker && root && !root->implicitWorker &&
        (hc->boundFbo != root->boundFbo || hc->currentProgram != root->currentProgram)) {
        GuestErrorScope quiet(hc);
        if (hc->boundFbo != root->boundFbo) {
            if (hc->fn.glBindFramebuffer) hc->fn.glBindFramebuffer(0x8D40, root->boundFbo);
            else if (hc->fn.glBindFramebufferOES) hc->fn.glBindFramebufferOES(0x8D40, root->boundFbo);
            hc->boundFbo = root->boundFbo;
            hc->readsOtherFbo = false;
        }
        if (hc->currentProgram != root->currentProgram) {
            if (hc->fn.glUseProgram) hc->fn.glUseProgram(root->currentProgram);
            hc->currentProgram = root->currentProgram;
        }
    }
    
    tls.proc = &p;
    tls.ctx = hc;
    tls.software = false;
    tls.lifetime = st.lifetime;
}

std::unique_ptr<HostContext> makeContext(Process& p, int api, uint32_t guestContext, uint32_t sharegroup, bool worker) {
    State& st = S(p);
    HostContext* root = nullptr;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = st.shareRoot.find(sharegroup);
        if (it != st.shareRoot.end()) root = it->second;
    }
    auto hc = std::make_unique<HostContext>();
    hc->api = api;
    hc->trace = p.config().glTrace;
    hc->guestContext = guestContext;
    hc->guestSharegroup = sharegroup;
    hc->implicitWorker = worker;
    bool desktop = false;
    // ES 1.1 guests: a native ES 1.1 context when the driver has one; otherwise
    // (or with "gles1Emulate", or HVM_GL1_EMULATE=1) an ES 2/3 context with the fixed-function
    // pipeline emulated in shaders (Gles1Emu.cpp).
    const char* forceEmu = std::getenv("HVM_GL1_EMULATE");
    bool emulate = api == 1 && (p.config().gles1Emulate || (forceEmu && *forceEmu && *forceEmu != '0'));
    if (!emulate) {
        hc->handle = st.platform->createContext(api, root ? root->handle : nullptr, desktop);
        if (!hc->handle && root) hc->handle = st.platform->createContext(api, nullptr, desktop);   // e.g. ES1 and ES2 can't share
    }
    if (!hc->handle && api == 1) {
        emulate = true;
        desktop = false;
        hc->handle = st.platform->createContext(2, root ? root->handle : nullptr, desktop);
        if (!hc->handle && root) hc->handle = st.platform->createContext(2, nullptr, desktop);
        if (hc->handle) p.log(LogLevel::Info, "GPU: OpenGL ES 1.1 runs on an ES 2 context (fixed function in shaders)");
    }
    if (!hc->handle) {
        p.log(LogLevel::Error, std::string("GPU: couldn't create a host OpenGL ES ") + std::to_string(api) + " context");
        return nullptr;
    }
    hc->desktop = desktop;
    if (emulate) hc->api = 2;          // resolve the table as an ES 2 context
    loadFns(*st.platform, *hc);
    if (emulate) {
        hc->api = 1;
        installGles1Emulation(*hc);
    }
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.shareRoot.count(sharegroup)) st.shareRoot[sharegroup] = hc.get();
    }
    return hc;
}

} // namespace

std::unique_ptr<HostContext> openOwnContext(Process& p, uint32_t guestSharegroup) {
    State& st = S(p);
    auto own = std::make_unique<HostContext>();
    void* shared = nullptr;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        const auto root = st.shareRoot.find(guestSharegroup);
        if (!st.platform || root == st.shareRoot.end()) return nullptr;
        shared = root->second->handle;
        own->api = root->second->gles1 ? 2 : root->second->api;
    }
    own->guestSharegroup = guestSharegroup;
    own->handle = st.platform->createContext(own->api, shared, own->desktop);
    if (!own->handle) return nullptr;
    bool ready = false;
    useOwnContext(p, *own, [&] { loadFns(*st.platform, *own); ready = true; });
    if (ready) return own;
    closeOwnContext(p, *own);
    return nullptr;
}
bool useOwnContext(Process& p, HostContext& own, const std::function<void()>& work) {
    State& st = S(p);
    discardExpiredBinding();
    struct Back {   // also when `work` runs out of memory
        State& st;
        ~Back() { st.platform->makeCurrent(tls.ctx ? tls.ctx->handle : nullptr); }
    } back{st};
    const bool ready = st.platform->makeCurrent(own.handle);
    if (ready) work();
    return ready;
}
void closeOwnContext(Process& p, HostContext& own) {
    if (own.handle) S(p).platform->destroyContext(own.handle);
    own.handle = nullptr;
}
bool inOwnContext(Process& p, uint32_t guestSharegroup, const std::function<void(HostContext&)>& work) {
    const auto own = openOwnContext(p, guestSharegroup);
    if (!own) return false;
    struct Close {
        Process& p;
        HostContext& own;
        ~Close() { closeOwnContext(p, own); }
    } close{p, *own};
    return useOwnContext(p, *own, [&] { work(*own); if (own->fn.glFinish) own->fn.glFinish(); });
}

void sharegroupDestroy(Process& p, uint32_t guestSharegroup) {
    State& st = S(p);
    bool ownGoes = false;
    const uint32_t self = p.currentThread().id;
    std::vector<std::pair<uint64_t, uint32_t>> retiredHere;   // (retirement id, owner thread) retired by this call
    {
    std::lock_guard<std::mutex> lk(st.mu);
    for (const auto& kv : st.contexts) {
        if (kv.second && kv.second->guestSharegroup == guestSharegroup) return;   // a context still uses the group
    }
    ownGoes = true;
    st.shareRoot.erase(guestSharegroup);
    for (auto it = st.workers.begin(); it != st.workers.end();) {
        if (uint32_t(it->first) != guestSharegroup) { ++it; continue; }
        const uint32_t owner = uint32_t(it->first >> 32);
        std::unique_ptr<HostContext> hc = std::move(it->second);
        it = st.workers.erase(it);
        if (owner == self) {
            // The caller owns it, so no other thread can hold it: free it now.
            if (tls.proc == &p && tls.ctx == hc.get()) {
                st.platform->makeCurrent(nullptr);   // unbind before the native context goes away
                tls.ctx = nullptr;
            }
            if (hc->handle) st.platform->destroyContext(hc->handle);
        } else {
            // A live thread may hold it in tls.ctx: keep the object valid and let that thread drop it.
            hc->retired = true;
            hc->retireId = st.nextRetireId++;
            retiredHere.emplace_back(hc->retireId, owner);
            st.retiredWorkers.push_back(std::move(hc));
        }
    }
    }
    if (ownGoes) { p.effects().forget(guestSharegroup); p.pictures().forget(guestSharegroup); }
    if (retiredHere.empty()) return;
    // Workers of other threads are retired above; if an owner has already exited (its exit hook ran before
    // the retirement), nobody will drop them: take a fresh snapshot (outside st.mu, to keep the lock order
    // simple) and free whatever nobody can hold any more.
    const std::vector<uint32_t> liveNow = p.liveThreadIds();
    std::lock_guard<std::mutex> lk(st.mu);
    for (const auto& [id, owner] : retiredHere) {
        if (std::find(liveNow.begin(), liveNow.end(), owner) != liveNow.end()) continue;
        // Match by retirement id, not address: a context released by its owner may be followed by a new
        // allocation at the same address.
        auto it = std::find_if(st.retiredWorkers.begin(), st.retiredWorkers.end(),
                               [retireId = id](const std::unique_ptr<HostContext>& c) { return c->retireId == retireId; });
        if (it == st.retiredWorkers.end()) continue;   // the owner already released it
        if ((*it)->handle) { st.platform->destroyContext((*it)->handle); (*it)->handle = nullptr; }
        st.retiredWorkers.erase(it);
    }
}

void threadExit(Process& p) {
    if (!enabled(p)) return;
    releaseRetiredCurrent(p);
    if (tls.proc != &p || tls.lifetime.expired()) return;
    if (tls.ctx) S(p).platform->makeCurrent(nullptr);   // one that stays current on a thread that is gone can never be destroyed
    tls = {};
}

void processEnd(Process& p) {
    if (!enabled(p)) return;
    discardExpiredBinding();
    State& st = S(p);
    if (!st.platform) return;   // it never drew anything with the graphics chip
    p.effects().forget();
    if (tls.proc == &p) {
        if (tls.ctx) st.platform->makeCurrent(nullptr);
        tls = {};
    }
    std::lock_guard<std::mutex> lk(st.mu);
    const auto destroy = [&](const std::unique_ptr<HostContext>& hc) {
        if (hc && hc->handle) st.platform->destroyContext(std::exchange(hc->handle, nullptr));
    };
    st.shareRoot.clear();
    for (const auto& [key, hc] : st.workers) destroy(hc);
    for (const auto& hc : st.retiredWorkers) destroy(hc);
    for (const auto& [guest, hc] : st.contexts) destroy(hc);
    st.workers.clear();
    st.retiredWorkers.clear();
    st.contexts.clear();
}

HostContext* currentHostContext() { discardExpiredBinding(); return tls.ctx; }

// ------------------------------------------------------------ current context ---

HostContext* hgCurrent(Ctx& x) {
    discardExpiredBinding();
    // Its sharegroup died while this thread had it current: release it here, on the owning thread,
    // then fall through to the no-context path below.
    releaseRetiredCurrent(x.proc);
    if (tls.proc == &x.proc && tls.ctx) return tls.ctx;
    if (tls.proc == &x.proc && tls.software) return nullptr;
    // No context on this thread. iOS apps (Cocos2d texture loaders, for one) issue
    // GL from worker threads after setting the shared context there; when they
    // don't, the software path borrowed the last active context. A host context
    // can't be current on two threads, so give this thread its own context in the
    // same share group instead.
    State& st = S(x.proc);
    uint32_t guest = 0;
    int api = 2;
    uint32_t sg = 0;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        guest = st.lastGuestContext;
        auto it = st.contexts.find(guest);
        if (it == st.contexts.end() || !it->second) return nullptr;
        api = it->second->api;
        sg = it->second->guestSharegroup;
    }
    const uint64_t k = key2(x.proc.currentThread().id, sg);
    HostContext* hc = nullptr;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = st.workers.find(k);
        if (it != st.workers.end()) hc = it->second.get();
    }
    if (!hc) {
        auto made = makeContext(x.proc, api, 0, sg, true);
        if (!made) return nullptr;
        x.proc.log(LogLevel::Info, "GPU: thread " + std::to_string(x.proc.currentThread().id) +
                                       " issued GL without a current context; gave it a shared worker context");
        hc = made.get();
        std::lock_guard<std::mutex> lk(st.mu);
        st.workers[k] = std::move(made);
    }
    bind(x.proc, hc);
    return hc;
}

void hgMissing(Ctx& x, HostContext* hc, const char* name) {
    State& st = S(x.proc);
    std::lock_guard<std::mutex> lk(st.mu);
    const std::string key = std::string(hc ? name : "(no current context)");
    if (!st.missingLogged.insert(key).second) return;
    if (!hc) x.proc.log(LogLevel::Warning, std::string("GPU: ") + name + " called with no current EAGLContext; ignored");
    else x.proc.log(LogLevel::Warning, std::string("GPU: the host driver has no ") + name + "; the call is ignored");
}

#define HG_PTR(x, g) ((g) ? static_cast<void*>((x).mem.host(g)) : nullptr)

// HVM_GL_DEBUG=1: check glGetError after every forwarded call and log the first
// errors with the call that raised them. HVM_GL_DEBUG=2 also logs every call with
// its arguments. HVM_GL_DUMP_SHADERS=<dir> writes each shader's source there.
static const bool hgDebug = [] { const char* e = std::getenv("HVM_GL_DEBUG"); return e && *e && *e != '0'; }();
static const int hgDebugLevel = [] { const char* e = std::getenv("HVM_GL_DEBUG"); return e ? std::atoi(e) : 0; }();
inline void hgArg(std::string& s, float v) { char b[32]; std::snprintf(b, sizeof b, "%g", double(v)); s += b; }
inline void hgArg(std::string& s, uint64_t v) { s += std::to_string(v); }
template <typename T> inline void hgArg(std::string& s, T v) {
    char b[32];
    if constexpr (std::is_signed_v<T>) std::snprintf(b, sizeof b, "%d", int(v));
    else std::snprintf(b, sizeof b, v > 0xFFFF ? "0x%x" : "%u", unsigned(v));
    s += b;
}
template <typename... A> std::string hgArgs(A... a) {
    std::string s;
    ((s += s.empty() ? "" : ", ", hgArg(s, a)), ...);
    return s;
}
static int32_t hgGetIntFwd(HostContext* hc, uint32_t pname);
// "(framebuffer 3 status 0x8cd6: color0 renderbuffer 2 640x960 0x8058, depth renderbuffer 4 0x0 0x81a5)":
// the bound framebuffer's status and each attachment, for GL_INVALID_FRAMEBUFFER_OPERATION.
static std::string hgDescribeFramebuffer(HostContext* hc) {
    if (!hc || !hc->fn.glGetIntegerv) return std::string();
    // A native ES 1.1 context has only the OES spellings.
    const bool oes = hc->api == 1 && !hc->gles1 && !hc->desktop && hc->fn.glCheckFramebufferStatusOES;
    auto checkStatus = oes ? hc->fn.glCheckFramebufferStatusOES : hc->fn.glCheckFramebufferStatus;
    auto attachmentParam = oes ? hc->fn.glGetFramebufferAttachmentParameterivOES : hc->fn.glGetFramebufferAttachmentParameteriv;
    auto bindRb = oes ? hc->fn.glBindRenderbufferOES : hc->fn.glBindRenderbuffer;
    auto rbParam = oes ? hc->fn.glGetRenderbufferParameterivOES : hc->fn.glGetRenderbufferParameteriv;
    if (!checkStatus) return std::string();
    int32_t fbo = 0;
    hc->fn.glGetIntegerv(0x8CA6, &fbo);   // FRAMEBUFFER_BINDING
    char b[96];
    std::snprintf(b, sizeof b, "(framebuffer %d status 0x%04x", fbo, checkStatus(0x8D40));
    std::string out = b;
    if (attachmentParam) {
        const struct { uint32_t point; const char* label; } points[] = {{0x8CE0, "color0"}, {0x8D00, "depth"}, {0x8D20, "stencil"}};
        int32_t savedRb = 0;
        hc->fn.glGetIntegerv(0x8CA7, &savedRb);   // RENDERBUFFER_BINDING
        bool first = true;
        for (const auto& pt : points) {
            int32_t type = 0, objName = 0;
            attachmentParam(0x8D40, pt.point, 0x8CD0, &type);   // OBJECT_TYPE
            if (!type) continue;
            attachmentParam(0x8D40, pt.point, 0x8CD1, &objName);  // OBJECT_NAME
            std::snprintf(b, sizeof b, "%s %s %s %d", first ? ":" : ",", pt.label,
                          type == 0x8D41 ? "renderbuffer" : type == 0x1702 ? "texture" : "object", objName);
            out += b;
            first = false;
            if (type == 0x8D41 && bindRb && rbParam) {
                int32_t w = 0, h = 0, fmt = 0;
                bindRb(0x8D41, uint32_t(objName));
                rbParam(0x8D41, 0x8D42, &w);
                rbParam(0x8D41, 0x8D43, &h);
                rbParam(0x8D41, 0x8D44, &fmt);
                std::snprintf(b, sizeof b, " %dx%d 0x%04x", w, h, fmt);
                out += b;
            }
        }
        if (bindRb) bindRb(0x8D41, uint32_t(savedRb));
        if (first) out += ": no attachments";
    }
    // The queries themselves may raise errors on an odd framebuffer: never report those.
    for (int i = 0; i < 8 && hc->fn.glGetError && hc->fn.glGetError(); ++i) {}
    return out + ")";
}

template <typename F> static void hgAfter(Ctx& x, HostContext* hc, const char* name, F args) {
    if (hgDebugLevel >= 2) x.proc.log(LogLevel::Debug, std::string("GL ") + name + "(" + args() + ")");
    if (hc->trace && name[2] == 'D' && (std::strncmp(name, "glDrawArrays", 12) == 0 || std::strncmp(name, "glDrawElements", 14) == 0))
        x.proc.perf().glDraws++;
    if (!hc->fn.glGetError) return;
    const uint32_t e = hc->fn.glGetError();
    if (!e) return;
    // The check consumed the error: keep it for the guest's own glGetError.
    if (!hc->guestError) hc->guestError = e;
    if (hc->trace) {
        x.proc.perf().glErrors++;
        char code[8];
        std::snprintf(code, sizeof code, "%04x", e);
        const std::string key = std::string(name) + " -> 0x" + code + (hc->implicitWorker ? " [worker]" : " [main]");
        // The first occurrence keeps its arguments: "glBindTexture(0x0de1, 1) -> 0x0502 [main]".
        std::string line = std::string(name) + "(" + args() + ")" + key.substr(std::strlen(name));
        // An incomplete framebuffer: say which attachment, so a phone report explains it.
        if ((e == 0x0506 || std::strncmp(name, "glFramebuffer", 13) == 0) && hc->fboDescribes < 32) {
            ++hc->fboDescribes;
            line += " " + hgDescribeFramebuffer(hc);
        }
        // A buffer upload with nothing bound: say what is bound, so a phone report shows it.
        if (std::strncmp(name, "glBuffer", 8) == 0 && hc->fn.glGetIntegerv) {
            int32_t array = 0, element = 0, vao = 0;
            hc->fn.glGetIntegerv(0x8894 /*ARRAY_BUFFER_BINDING*/, &array);
            hc->fn.glGetIntegerv(0x8895 /*ELEMENT_ARRAY_BUFFER_BINDING*/, &element);
            hc->fn.glGetIntegerv(0x85B5 /*VERTEX_ARRAY_BINDING*/, &vao);
            for (int i = 0; i < 8 && hc->fn.glGetError(); ++i) {}
            line += " (array buffer " + std::to_string(array) + ", element buffer " + std::to_string(element) +
                    ", vertex array " + std::to_string(vao) + ")";
        }
        x.proc.noteGLError(key, std::move(line));
    }
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 200)
        x.proc.log(LogLevel::Warning, std::string("GPU: ") + name + " raised GL error 0x" + [&] { char b[8]; std::snprintf(b, 8, "%04x", e); return std::string(b); }() +
                                          (hc->implicitWorker ? " [worker]" : " [main]") +
                                          (e == 0x0506 && hc->fboDescribes < 64 && ++hc->fboDescribes ? " " + hgDescribeFramebuffer(hc) : std::string()));
}

static int32_t hgGetIntFwd(HostContext* hc, uint32_t pname) {
    int32_t v[4] = {};
    if (hc && hc->fn.glGetIntegerv) hc->fn.glGetIntegerv(pname, v);
    return v[0];
}
// A gl*Pointer argument is an offset into the bound GL_ARRAY_BUFFER, or a guest address.
const void* hgArrayPtr(Ctx& x, GuestPtr g) {
    HostContext* hc = hgCurrent(x);
    if (!g) return nullptr;
    if (hgGetInt(hc, kArrayBufferBinding)) return reinterpret_cast<const void*>(uintptr_t(g));
    return x.mem.host(g);
}
const void* hgIndexPtr(Ctx& x, GuestPtr g) {
    HostContext* hc = hgCurrent(x);
    if (hgGetInt(hc, kElementArrayBufferBinding)) return reinterpret_cast<const void*>(uintptr_t(g));
    return g ? x.mem.host(g) : nullptr;
}

// Guest pointer for a host pointer the driver hands back (client array pointers).
static uint32_t toGuest(Ctx& x, const void* p) {
    if (!p) return 0;
    const uint8_t* base = x.mem.host(0);
    const uintptr_t a = uintptr_t(p), b = uintptr_t(base);
    if (a >= b && a - b < (uint64_t(1) << 32)) return uint32_t(a - b);
    return uint32_t(a);   // an offset into a bound buffer
}

#define hg_glViewport hg_glViewportGenerated
#define hg_glScissor hg_glScissorGenerated
#define hg_glFramebufferTexture2D hg_glFramebufferTexture2DGenerated
#define hg_glFramebufferTexture2DOES hg_glFramebufferTexture2DOESGenerated
#define hg_glGetRenderbufferParameteriv hg_glGetRenderbufferParameterivGenerated
#define hg_glGetRenderbufferParameterivOES hg_glGetRenderbufferParameterivOESGenerated
#define hg_glReadPixels hg_glReadPixelsGenerated
#define hg_glRenderbufferStorage hg_glRenderbufferStorageGenerated
#define hg_glRenderbufferStorageOES hg_glRenderbufferStorageOESGenerated
#define hg_glRenderbufferStorageMultisampleAPPLE hg_glRenderbufferStorageMultisampleAPPLEGenerated
#define hg_glRenderbufferStorageMultisample hg_glRenderbufferStorageMultisampleGenerated
#define hg_glPointSize hg_glPointSizeGenerated
#define hg_glClear hg_glClearGenerated
#define hg_glDrawArrays hg_glDrawArraysGenerated
#define hg_glDrawElements hg_glDrawElementsGenerated
#define hg_glDrawRangeElementsBaseVertex hg_glDrawRangeElementsBaseVertexGenerated
#define hg_glLineWidth hg_glLineWidthGenerated
#define hg_glCopyTexImage2D hg_glCopyTexImage2DGenerated
#define hg_glCopyTexSubImage2D hg_glCopyTexSubImage2DGenerated
#define hg_glDeleteTextures hg_glDeleteTexturesGenerated
#define hg_glBindTexture hg_glBindTextureGenerated
#define hg_glUniformMatrix4fv hg_glUniformMatrix4fvGenerated
#define hg_glUniform4f hg_glUniform4fGenerated
#define hg_glUniform4fv hg_glUniform4fvGenerated
#define hg_glColor4f hg_glColor4fGenerated
#define hg_glScalef hg_glScalefGenerated
#define hg_glTexStorage2DEXT hg_glTexStorage2DEXTGenerated
#define hg_glBlitFramebuffer hg_glBlitFramebufferGenerated
#define hg_glDeleteFramebuffers hg_glDeleteFramebuffersGenerated
#define hg_glDeleteFramebuffersOES hg_glDeleteFramebuffersOESGenerated
#define hg_glActiveTexture hg_glActiveTextureGenerated
#define hg_glBufferData hg_glBufferDataGenerated
#define hg_glBufferSubData hg_glBufferSubDataGenerated
#define hg_glDeleteBuffers hg_glDeleteBuffersGenerated
#define hg_glVertexPointer hg_glVertexPointerGenerated
#define hg_glTexCoordPointer hg_glTexCoordPointerGenerated
#define HOSTGL_WRAPPERS
#include "runtime/gl/HostGLTable.inc"
#undef HOSTGL_WRAPPERS
#undef hg_glActiveTexture
#undef hg_glBufferData
#undef hg_glBufferSubData
#undef hg_glDeleteBuffers
#undef hg_glVertexPointer
#undef hg_glTexCoordPointer
#undef hg_glViewport
#undef hg_glScissor
#undef hg_glFramebufferTexture2D
#undef hg_glFramebufferTexture2DOES
#undef hg_glGetRenderbufferParameteriv
#undef hg_glGetRenderbufferParameterivOES
#undef hg_glReadPixels
#undef hg_glRenderbufferStorage
#undef hg_glRenderbufferStorageOES
#undef hg_glRenderbufferStorageMultisampleAPPLE
#undef hg_glRenderbufferStorageMultisample
#undef hg_glPointSize
#undef hg_glClear
#undef hg_glDrawArrays
#undef hg_glDrawElements
#undef hg_glDrawRangeElementsBaseVertex
#undef hg_glLineWidth
#undef hg_glCopyTexImage2D
#undef hg_glCopyTexSubImage2D
#undef hg_glDeleteTextures
#undef hg_glBindTexture
static HostContext* glitched(Ctx& x) { return x.proc.corruptor().enabled() ? hgCurrent(x) : nullptr; }
void hg_glBindTexture(Ctx& x, uint32_t target, uint32_t texture) {
    if (x.proc.pictures().watching() && target == 0x0DE1) if (HostContext* hc = hgCurrent(x)) x.proc.pictures().binds(hc->guestSharegroup, texture);
    if (target == 0x0DE1) if (HostContext* hc = glitched(x)) x.proc.glitcher().bindsTexture(hc, texture);
    hg_glBindTextureGenerated(x, target, texture);
}
// Corruption Mode (gl/Glitch.hpp) has to know what the game's buffers and pictures are.
void hg_glActiveTexture(Ctx& x, uint32_t unit) {
    // Some native drivers accept combined shader image units beyond their
    // ES1 fixed-function limit. Keep the guest and driver on the same unit.
    constexpr uint32_t texture0 = 0x84C0;
    if (unit - texture0 >= 2 && x.proc.isAndroid()) {
        if (auto* hc = hgCurrent(x); hc && hc->api == 1) {
            const auto limit = hgGetInt(hc, 0x84E2 /*MAX_TEXTURE_UNITS*/);
            if (limit > 0 && unit - texture0 >= uint32_t(limit)) {
                if (!hc->guestError) hc->guestError = 0x0500;
                return;
            }
        }
    }
    if (HostContext* hc = glitched(x)) x.proc.glitcher().activeTexture(hc, unit);
    hg_glActiveTextureGenerated(x, unit);
}
void hg_glBufferData(Ctx& x, uint32_t target, int32_t size, GuestPtr data, uint32_t usage) {
    if (HostContext* hc = glitched(x); hc && size >= 0) x.proc.glitcher().fillsBuffer(hc, target, size_t(size), HG_PTR(x, data));
    hg_glBufferDataGenerated(x, target, size, data, usage);
}
void hg_glBufferSubData(Ctx& x, uint32_t target, int32_t offset, int32_t size, GuestPtr data) {
    if (HostContext* hc = glitched(x); hc && offset >= 0 && size > 0) x.proc.glitcher().fillsPart(hc, target, size_t(offset), size_t(size), HG_PTR(x, data));
    hg_glBufferSubDataGenerated(x, target, offset, size, data);
}
void hg_glDeleteBuffers(Ctx& x, int32_t n, GuestPtr names) {
    if (HostContext* hc = glitched(x); hc && names) for (int32_t i = 0; i < n; ++i) x.proc.glitcher().deletesBuffer(hc, x.mem.read<uint32_t>(names + uint32_t(i) * 4));
    hg_glDeleteBuffersGenerated(x, n, names);
}
void hg_glVertexPointer(Ctx& x, int32_t size, uint32_t type, int32_t stride, GuestPtr data) {
    if (HostContext* hc = glitched(x)) x.proc.glitcher().points(hc, false, size, type, stride, hgArrayPtr(x, data));
    hg_glVertexPointerGenerated(x, size, type, stride, data);
}
void hg_glTexCoordPointer(Ctx& x, int32_t size, uint32_t type, int32_t stride, GuestPtr data) {
    if (HostContext* hc = glitched(x)) x.proc.glitcher().points(hc, true, size, type, stride, hgArrayPtr(x, data));
    hg_glTexCoordPointerGenerated(x, size, type, stride, data);
}
#undef hg_glUniformMatrix4fv
void hg_glUniformMatrix4fv(Ctx& x, int32_t location, int32_t count, uint32_t transpose, GuestPtr value) {
    if (x.proc.corruptor().hasGraphics() && count > 0 && count <= 256 && value) {
        if (HostContext* hc = hgCurrent(x); hc && hc->fn.glUniformMatrix4fv) {
            std::vector<float> mats(size_t(count) * 16);
            x.mem.copyOut(mats.data(), value, mats.size() * sizeof(float));
            const uint32_t key = x.proc.glitcher().key(hc);
            for (int32_t i = 0; i < count; ++i) x.proc.corruptor().filterMatrix4(key, &mats[size_t(i) * 16], i, count);
            hc->fn.glUniformMatrix4fv(location, count, uint8_t(transpose), mats.data());
            return;
        }
    }
    hg_glUniformMatrix4fvGenerated(x, location, count, transpose, value);
}
#undef hg_glUniform4f
void hg_glUniform4f(Ctx& x, int32_t location, float v0, float v1, float v2, float v3) {
    float v[4] = {v0, v1, v2, v3};
    if (x.proc.corruptor().hasGraphics()) if (HostContext* hc = hgCurrent(x)) x.proc.corruptor().filterVec4(x.proc.glitcher().key(hc), v);
    hg_glUniform4fGenerated(x, location, v[0], v[1], v[2], v[3]);
}
#undef hg_glUniform4fv
void hg_glUniform4fv(Ctx& x, int32_t location, int32_t count, GuestPtr value) {
    if (x.proc.corruptor().hasGraphics() && count > 0 && count <= 1024 && value) {
        if (HostContext* hc = hgCurrent(x); hc && hc->fn.glUniform4fv) {
            std::vector<float> vecs(size_t(count) * 4);
            x.mem.copyOut(vecs.data(), value, vecs.size() * sizeof(float));
            const uint32_t key = x.proc.glitcher().key(hc);
            for (int32_t i = 0; i < count; ++i) x.proc.corruptor().filterVec4(key, &vecs[size_t(i) * 4], i, count);
            hc->fn.glUniform4fv(location, count, vecs.data());
            return;
        }
    }
    hg_glUniform4fvGenerated(x, location, count, value);
}
#undef hg_glColor4f
void hg_glColor4f(Ctx& x, float r, float g, float b, float a) {
    if (x.proc.corruptor().hasGraphics()) if (HostContext* hc = hgCurrent(x)) x.proc.corruptor().filterColor4(r, g, b, a, x.proc.glitcher().key(hc));
    hg_glColor4fGenerated(x, r, g, b, a);
}
#undef hg_glScalef
void hg_glScalef(Ctx& x, float sx, float sy, float sz) {
    if (x.proc.corruptor().hasGraphics()) x.proc.corruptor().filterScale3(sx, sy, sz);
    hg_glScalefGenerated(x, sx, sy, sz);
}
#undef hg_glTexStorage2DEXT
#undef hg_glBlitFramebuffer
#undef hg_glDeleteFramebuffers
#undef hg_glDeleteFramebuffersOES

// Backing-size fallback (see OpenGLES.cpp maybeGrowDrawableForViewport): when
// glViewport exceeds a CAEAGLLayer drawable, grow that drawable and its depth
// and stencil renderbuffers. presentRenderbuffer reads the full frame back and
// the compositor scales it into the layer (kCAGravityResize). Offscreen FBOs
// are left alone so a large viewport there still clips as OpenGL specifies.
constexpr int kMaxDrawableFallback = 4096;
constexpr uint32_t kDepthAttachment = 0x8D00, kStencilAttachment = 0x8D20;
constexpr uint32_t kRenderbufferInternalFormat = 0x8D44;

// Same rule as the software renderer (OpenGLES.cpp): only a viewport of the drawable's own shape
// is a design-sized picture to scale up; another shape (N.O.V.A. 2's square texture pass) clips.
bool viewportMatchesDrawableShape(int32_t vw, int32_t vh, int32_t bw, int32_t bh) {
    if (vw <= 0 || vh <= 0 || bw <= 0 || bh <= 0) return false;
    const double a = double(vw) / double(vh), b = double(bw) / double(bh);
    return std::abs(a - b) <= 0.03 * b;
}
void maybeGrowHostDrawable(Ctx& x, int32_t vw, int32_t vh) {
    if (vw <= 0 || vh <= 0 || vw > kMaxDrawableFallback || vh > kMaxDrawableFallback) return;
    HostContext* hc = hgCurrent(x);
    if (!hc) return;
    GuestErrorScope quiet(hc);
    auto attachmentParam = hc->fn.glGetFramebufferAttachmentParameteriv
        ? hc->fn.glGetFramebufferAttachmentParameteriv
        : hc->fn.glGetFramebufferAttachmentParameterivOES;
    auto bindRb = hc->fn.glBindRenderbuffer ? hc->fn.glBindRenderbuffer : hc->fn.glBindRenderbufferOES;
    auto rbParam = hc->fn.glGetRenderbufferParameteriv
        ? hc->fn.glGetRenderbufferParameteriv
        : hc->fn.glGetRenderbufferParameterivOES;
    auto storage = hc->fn.glRenderbufferStorage ? hc->fn.glRenderbufferStorage : hc->fn.glRenderbufferStorageOES;
    if (!attachmentParam || !bindRb || !rbParam || !storage) return;

    const int32_t fbo = hgGetInt(hc, kFramebufferBinding);
    if (fbo == 0) return;
    int32_t colorType = 0, colorName = 0;
    attachmentParam(kFramebuffer, kColorAttachment0, kFbAttachmentObjectType, &colorType);
    attachmentParam(kFramebuffer, kColorAttachment0, kFbAttachmentObjectName, &colorName);
    if (uint32_t(colorType) != kRenderbuffer || colorName == 0) return;

    State& st = S(x.proc);
    Drawable d;
    const uint64_t key = key2(hc->guestSharegroup, uint32_t(colorName));
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = st.drawables.find(key);
        if (it == st.drawables.end() || !it->second.layer) return;
        d = it->second;
    }
    if (vw <= d.width && vh <= d.height) return;
    if (!viewportMatchesDrawableShape(vw, vh, d.width, d.height)) return;   // another shape: clip, as iOS does
    const int nw = std::max(d.width, int(vw));
    const int nh = std::max(d.height, int(vh));

    const int32_t savedRb = hgGetInt(hc, kRenderbufferBinding);
    auto resizeRb = [&](uint32_t name, uint32_t format) {
        bindRb(kRenderbuffer, name);
        bool handled = false;
        bool ok = false;
        if (name == uint32_t(colorName) && st.platform)
            ok = st.platform->drawableStorage(hc->handle, d.layer, nw, nh, handled);
        if (!handled) {
            storage(kRenderbuffer, format, nw, nh);
            ok = true;
        }
        return ok;
    };
    if (!resizeRb(uint32_t(colorName), kRgba8)) {
        bindRb(kRenderbuffer, uint32_t(savedRb));
        return;
    }
    const uint32_t points[] = {kDepthAttachment, kStencilAttachment};
    for (uint32_t point : points) {
        int32_t type = 0, name = 0;
        attachmentParam(kFramebuffer, point, kFbAttachmentObjectType, &type);
        attachmentParam(kFramebuffer, point, kFbAttachmentObjectName, &name);
        if (uint32_t(type) != kRenderbuffer || name == 0 || name == colorName) continue;
        bindRb(kRenderbuffer, uint32_t(name));
        int32_t fmt = 0;
        rbParam(kRenderbuffer, kRenderbufferInternalFormat, &fmt);
        if (fmt) storage(kRenderbuffer, uint32_t(fmt), nw, nh);
    }
    bindRb(kRenderbuffer, uint32_t(savedRb));

    Placement again;
    bool resend = false;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = st.drawables.find(key);
        if (it == st.drawables.end()) return;
        const int oldW = it->second.width, oldH = it->second.height;
        it->second.width = nw;
        it->second.height = nh;
        auto pl = st.placed.find(d.layer);
        if (d.layer && pl != st.placed.end() && oldW > 0 && oldH > 0 && nw > 0 && nh > 0) {
            const float fx = float(oldW) / float(nw), fy = float(oldH) / float(nh);
            pl->second.unit[0] *= fx; pl->second.unit[1] *= fx;
            pl->second.unit[2] *= fy; pl->second.unit[3] *= fy;
            again = pl->second;
            resend = true;
        }
    }
    if (resend) st.platform->layerGeometry(d.layer, again.unit);
    x.proc.log(LogLevel::Info, "GPU: drawable grown from " + std::to_string(d.width) + "x" + std::to_string(d.height) +
                                   " to " + std::to_string(nw) + "x" + std::to_string(nh) +
                                   " (viewport exceeds CAEAGLLayer backing)");
}

// ------------------------------------------------------------ higher resolution ---
// With ProcessConfig::resolutionScale k > 1 the game's drawable is stored at k times the size it
// asked for, and everything the game learns about it stays at its own size: renderbuffer width
// and height, the viewport and scissor box it reads back. Its viewport and scissor are scaled on
// the way in, so a game that draws to "the screen" fills the larger buffer and its 3D edges come
// out k times sharper; the platform shrinks the picture to the layer as it already does for a
// drawable larger than its layer. Depth and stencil buffers attached beside the drawable, and
// multisample buffers of the drawable's size (resolved into it), follow. Render-to-texture
// framebuffers are left at their own size. Known gap: shader-set point sizes are not scaled.
int resolutionFactor(Process& p) {
    if (!S(p).platform) return 1;
    return std::clamp(p.config().resolutionScale, 1, 3);
}
void noLongerBlank(Process& p, HostContext* hc, uint32_t texture) {
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    if (const auto it = st.textures.find(key2(hc->guestSharegroup, texture)); it != st.textures.end()) it->second.blank = false;
}
// How a texture was made, with higher resolution.
State::TexInfo textureInfo(Process& p, HostContext* hc, uint32_t texture) {
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    const auto it = st.textures.find(key2(hc->guestSharegroup, texture));
    return texture && it != st.textures.end() ? it->second : State::TexInfo{};
}
// Whether a part is inside of a texture of this size; if not, the game hears what a driver says to that.
bool fits(HostContext* hc, const State::TexInfo& info, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (x >= 0 && y >= 0 && int64_t(x) + w <= info.w && int64_t(y) + h <= info.h) return true;
    if (!hc->guestError) hc->guestError = 0x0501;   // INVALID_VALUE
    return false;
}
// It is made anew in a way that nobody notes down here, or it is gone: its number says nothing about its size any more.
void forgetTexture(Process& p, HostContext* hc, uint32_t texture) {
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    st.textures.erase(key2(hc->guestSharegroup, texture));
}
void hg_glDeleteTextures(Ctx& x, int32_t n, GuestPtr names) {
    if (HostContext* hc = hgCurrent(x); hc && names)
        for (int32_t i = 0; i < n; ++i) {
            const uint32_t name = x.mem.read<uint32_t>(names + uint32_t(i) * 4);
            x.proc.pictures().deletes(hc->guestSharegroup, name);
            if (x.proc.corruptor().enabled()) x.proc.glitcher().deletesTexture(hc, name);
        }
    if (HostContext* hc = hgCurrent(x); hc && resolutionFactor(x.proc) > 1 && names)
        for (int32_t i = 0; i < n; ++i) forgetTexture(x.proc, hc, x.mem.read<uint32_t>(names + uint32_t(i) * 4));
    hg_glDeleteTexturesGenerated(x, n, names);
}
void hg_glTexStorage2DEXT(Ctx& x, uint32_t target, int32_t levels, uint32_t internalFormat, int32_t w, int32_t h) {
    HostContext* hc = hgCurrent(x);
    // Where the driver doesn't know this call, the texture stays what it was.
    if (hc && hc->fn.glTexStorage2DEXT && resolutionFactor(x.proc) > 1 && target == 0x0DE1) forgetTexture(x.proc, hc, uint32_t(hgGetInt(hc, 0x8069)));
    hg_glTexStorage2DEXTGenerated(x, target, levels, internalFormat, w, h);
}
// Fast forward runs more frames than a display shows. One that would be ready before the display wants the next is run by the
// game as ever, and only not drawn: the driver's work for each call is a good part of what a frame costs. It begins with the
// game's glClear, after which nothing of the picture before is needed, and it ends with the present.
constexpr int64_t kDisplayNs = 15'000'000;
int64_t phoneNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// The renderbuffer that the bound framebuffer draws into, 0 for a texture. `reading`: that a game reads from, which may be another.
uint32_t boundColorBuffer(HostContext* hc, bool reading = false) {
    const auto attachmentParam = hc->fn.glGetFramebufferAttachmentParameteriv ? hc->fn.glGetFramebufferAttachmentParameteriv : hc->fn.glGetFramebufferAttachmentParameterivOES;
    const bool other = reading && hc->readsOtherFbo;
    if (!attachmentParam || !(other ? uint32_t(hgGetInt(hc, kReadFramebufferBinding)) : hc->boundFbo)) return 0;
    GuestErrorScope quiet(hc);
    const uint32_t target = other ? kReadFramebuffer : kFramebuffer;
    int32_t type = 0, name = 0;
    attachmentParam(target, kColorAttachment0, kFbAttachmentObjectType, &type);
    if (uint32_t(type) == kRenderbuffer) attachmentParam(target, kColorAttachment0, kFbAttachmentObjectName, &name);
    return uint32_t(name);
}
// Whether a clear leaves nothing of the picture before: not only a part of it, and every colour.
bool clearsAll(HostContext* hc) {
    int32_t mask[4] = {};
    if (hc->fn.glGetIntegerv) hc->fn.glGetIntegerv(0x0C23 /*COLOR_WRITEMASK*/, mask);
    return mask[0] && mask[1] && mask[2] && mask[3] && !(hc->fn.glIsEnabled && hc->fn.glIsEnabled(0x0C11 /*SCISSOR_TEST*/));
}
void beginsPicture(Process& p, HostContext* hc) {
    const int64_t now = phoneNs();
    if (hc->begunNs) {
        // Another clear within one picture; or it has stopped presenting here, and then it goes back to drawing all.
        if (now - hc->begunNs > 100'000'000) { hc->leavesOutFbo = 0; hc->begunNs = 0; }
        return;
    }
    State& st = S(p);
    if (hc->readsScreen || st.keepFrame) return;
    // Right after a touch, a game may draw its things in colours of their own and look which one is under the finger.
    if (now - p.lastTouchNs() < 150'000'000) return;
    const uint32_t buffer = boundColorBuffer(hc);
    if (!buffer || !clearsAll(hc)) return;
    std::lock_guard<std::mutex> lk(st.mu);
    const auto drawable = st.drawables.find(key2(hc->guestSharegroup, buffer));
    // Only where the same context presents it too: another one wouldn't know that something is missing.
    if (drawable == st.drawables.end() || !drawable->second.layer || drawable->second.presentedBy != hc) return;
    // The next picture may only add to this one. Where a game hasn't asked for that, nothing is promised to it after a
    // present, and it has to draw all of the next one anyway.
    if (drawable->second.keeps) return;
    hc->begunNs = now;
    const auto last = st.shownNs.find(drawable->second.layer);
    if (last == st.shownNs.end() || hc->usualNs <= 0 || double(now - last->second) + hc->usualNs >= double(kDisplayNs)) return;
    hc->leavesOutFbo = hc->boundFbo;
    hc->leftOut = true;
}
// A copy of the screen for a pause page, or which thing is under the finger by its color. The first time, a picture that is
// being left out is the one before it, which is all there and at most as old as a display's turn. Then none is left out.
void readsPicture(HostContext* hc) {
    if (!hc || hc->readsScreen || !boundColorBuffer(hc, true)) return;
    hc->readsScreen = true;
    hc->leavesOutFbo = 0;
}
bool leavesOut(const HostContext* hc) { return hc && hc->leavesOutFbo && hc->leavesOutFbo == hc->boundFbo; }
void hg_glClear(Ctx& x, uint32_t mask) {
    HostContext* hc = currentHostContext();
    if (hc && (mask & 0x4000) && (GuestClock::speed() > 1 || hc->leavesOutFbo)) beginsPicture(x.proc, hc);
    if (!leavesOut(hc)) hg_glClearGenerated(x, mask);
}
void hg_glDrawArrays(Ctx& x, uint32_t mode, int32_t first, int32_t count) {
    if (leavesOut(currentHostContext())) return;
    const auto draw = [&] { hg_glDrawArraysGenerated(x, mode, first, count); };
    if (HostContext* hc = glitched(x); hc && first >= 0 && count > 0) x.proc.glitcher().draws(hc, {first, count, 0, nullptr}, draw);
    else draw();
}
static void drawFromBase(Ctx& x, uint32_t mode, uint32_t first, uint32_t last,
                                      int32_t count, uint32_t type, GuestPtr indices, int32_t base) {
    auto* hc = hgCurrent(x);
    if (!hc || hc->fn.glDrawRangeElementsBaseVertex || !x.proc.isAndroid())
        return hg_glDrawRangeElementsBaseVertexGenerated(x, mode, first, last, count, type, indices, base);
    // Shift the offsets of all enabled per-vertex VBOs, leaving the index
    // buffer untouched. Validate the entire layout before changing any state.
    auto& gl = hc->fn;
    struct Attribute {
        uint32_t slot;
        int32_t buffer, size, type, normalized, stride;
        void* ptr = nullptr;
        uintptr_t shifted = 0;
    };
    std::vector<Attribute> attrs;
    const auto fallback = [&] { hgMissing(x, hc, "glDrawRangeElementsBaseVertex (unsupported layout)"); };
    if (!gl.glGetVertexAttribiv || !gl.glGetVertexAttribPointerv || !gl.glVertexAttribPointer ||
        !gl.glBindBuffer || !gl.glDrawElements) return fallback();
    const int limit = hgGetInt(hc, 0x8869);
    if (limit <= 0 || limit > 64) return fallback();
    for (int i = 0; i < limit; ++i) {
        auto get = [&](uint32_t key) { int32_t v = 0; gl.glGetVertexAttribiv(i, key, &v); return v; };
        if (!get(0x8622)) continue;
        if (hc->api >= 3 && get(0x88FE)) continue; // instanced
        if (hc->api >= 3 && get(0x88FD)) return fallback(); // integer input
        Attribute a{uint32_t(i), get(0x889F), get(0x8623), get(0x8625), get(0x886A), get(0x8624)};
        if (!a.buffer) return fallback();
        gl.glGetVertexAttribPointerv(i, 0x8645, &a.ptr);
        int stride = a.stride;
        if (!stride) {
            switch (a.type) {
                case 0x1400: case 0x1401: stride = a.size; break;
                case 0x1402: case 0x1403: case 0x140B: case 0x8D61: stride = a.size * 2; break;
                case 0x1406: case 0x140C: stride = a.size * 4; break;
                default: return fallback();
            }
        }
        const auto offset = reinterpret_cast<uintptr_t>(a.ptr);
        if (offset > UINT32_MAX) return fallback();
        const auto shifted = int64_t(offset) + int64_t(base) * stride;
        if (shifted < 0 || shifted > UINT32_MAX) return fallback();
        a.shifted = uintptr_t(shifted);
        attrs.push_back(a);
    }
    const auto* elements = hgIndexPtr(x, indices);
    const auto bound = hgGetInt(hc, kArrayBufferBinding);
    auto apply = [&](bool shift) {
        for (const auto& a : attrs) {
            gl.glBindBuffer(0x8892, a.buffer);
            gl.glVertexAttribPointer(a.slot, a.size, a.type, uint8_t(a.normalized), a.stride,
                                     shift ? reinterpret_cast<const void*>(a.shifted) : a.ptr);
        }
        gl.glBindBuffer(0x8892, bound);
    };
    apply(true);
    gl.glDrawElements(mode, count, type, elements);
    apply(false);
}

void hg_glDrawElements(Ctx& x, uint32_t mode, int32_t count, uint32_t type, GuestPtr indices) {
    if (leavesOut(currentHostContext())) return;
    const auto draw = [&] { hg_glDrawElementsGenerated(x, mode, count, type, indices); };
    if (HostContext* hc = glitched(x); hc && count > 0) x.proc.glitcher().draws(hc, {0, count, type, hgIndexPtr(x, indices)}, draw);
    else draw();
}

// Source's desktop GL shim uses this entry point even for an unshifted index buffer. The range is a hint, so ordinary ES
// draws are exact at base 0. Like every other draw it is left out of pictures nobody sees, and Corruption Mode knows of it.
void hg_glDrawRangeElementsBaseVertex(Ctx& x, uint32_t mode, uint32_t first, uint32_t last,
                                      int32_t count, uint32_t type, GuestPtr indices, int32_t base) {
    if (!base && x.proc.isAndroid()) return hg_glDrawElements(x, mode, count, type, indices);
    if (leavesOut(currentHostContext())) return;
    const auto draw = [&] { drawFromBase(x, mode, first, last, count, type, indices, base); };
    if (HostContext* hc = glitched(x); hc && count > 0) x.proc.glitcher().draws(hc, {0, count, type, hgIndexPtr(x, indices)}, draw);
    else draw();
}

int drawnScale(Process& p) {
    if (!enabled(p)) return 0;
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    int most = 0;
    for (const auto& [rb, d] : st.drawables) most = std::max(most, d.scale);
    return most;
}
int scaledRb(HostContext* hc, State& st, uint32_t rb) {
    if (!rb) return 1;
    std::lock_guard<std::mutex> lk(st.mu);
    auto it = st.scaledRbs.find(key2(hc->guestSharegroup, rb));
    return it == st.scaledRbs.end() ? 1 : it->second;
}
// The factor of the framebuffer bound for drawing, or for reading: that of its colour part.
int currentFramebufferScale(Process& p, HostContext* hc, bool reading = false) {
    State& st = S(p);
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (st.scaledRbs.empty() && !st.texturesGrew) return 1;
    }
    auto attachmentParam = hc->fn.glGetFramebufferAttachmentParameteriv
        ? hc->fn.glGetFramebufferAttachmentParameteriv : hc->fn.glGetFramebufferAttachmentParameterivOES;
    const bool other = reading && hc->readsOtherFbo;
    const uint32_t target = other ? kReadFramebuffer : kFramebuffer;
    if (!attachmentParam || hgGetInt(hc, other ? kReadFramebufferBinding : kFramebufferBinding) == 0) return 1;
    GuestErrorScope quiet(hc);
    int32_t type = 0, name = 0;
    attachmentParam(target, kColorAttachment0, kFbAttachmentObjectType, &type);
    if (type == 0) return 1;
    attachmentParam(target, kColorAttachment0, kFbAttachmentObjectName, &name);
    if (uint32_t(type) == kRenderbuffer) return scaledRb(hc, st, uint32_t(name));
    std::lock_guard<std::mutex> lk(st.mu);   // a texture that grew for a copy of the screen
    const auto it = st.textures.find(key2(hc->guestSharegroup, uint32_t(name)));
    return it == st.textures.end() ? 1 : it->second.scale;
}
// Depth and stencil renderbuffers attached beside the drawable follow its size: one at the game's
// size of the drawable is stored at the drawable's real size. The game may size them before or
// after the drawable, and make the drawable again at another size (Minecraft PE 1.1 made it at
// 568x320, then 1136x640): a depth buffer left at the other size limited drawing to a corner.
void reconcileScaledAttachments(Process& p, HostContext* hc) {
    State& st = S(p);
    auto attachmentParam = hc->fn.glGetFramebufferAttachmentParameteriv
        ? hc->fn.glGetFramebufferAttachmentParameteriv : hc->fn.glGetFramebufferAttachmentParameterivOES;
    auto bindRb = hc->fn.glBindRenderbuffer ? hc->fn.glBindRenderbuffer : hc->fn.glBindRenderbufferOES;
    auto rbParam = hc->fn.glGetRenderbufferParameteriv ? hc->fn.glGetRenderbufferParameteriv : hc->fn.glGetRenderbufferParameterivOES;
    auto storage = hc->fn.glRenderbufferStorage ? hc->fn.glRenderbufferStorage : hc->fn.glRenderbufferStorageOES;
    if (!attachmentParam || !bindRb || !rbParam || !storage || hgGetInt(hc, kFramebufferBinding) == 0) return;
    GuestErrorScope quiet(hc);
    int32_t colorType = 0, colorName = 0;
    attachmentParam(kFramebuffer, kColorAttachment0, kFbAttachmentObjectType, &colorType);
    if (uint32_t(colorType) != kRenderbuffer) return;
    attachmentParam(kFramebuffer, kColorAttachment0, kFbAttachmentObjectName, &colorName);
    const int k = scaledRb(hc, st, uint32_t(colorName));
    const int32_t savedRb = hgGetInt(hc, kRenderbufferBinding);
    int32_t cw = 0, ch = 0;
    bindRb(kRenderbuffer, uint32_t(colorName));
    rbParam(kRenderbuffer, kRenderbufferWidth, &cw);
    rbParam(kRenderbuffer, kRenderbufferHeight, &ch);
    for (uint32_t point : {kDepthAttachment, kStencilAttachment}) {
        int32_t type = 0, name = 0;
        attachmentParam(kFramebuffer, point, kFbAttachmentObjectType, &type);
        attachmentParam(kFramebuffer, point, kFbAttachmentObjectName, &name);
        if (uint32_t(type) != kRenderbuffer || name == 0 || name == colorName) continue;
        const int f = scaledRb(hc, st, uint32_t(name));
        bindRb(kRenderbuffer, uint32_t(name));
        int32_t w = 0, h = 0, fmt = 0;
        rbParam(kRenderbuffer, kRenderbufferWidth, &w);
        rbParam(kRenderbuffer, kRenderbufferHeight, &h);
        rbParam(kRenderbuffer, kRenderbufferInternalFormat, &fmt);
        // Same size as the colour buffer in the game's pixels, but not in the host's: store it again.
        if (!fmt || w / f != cw / k || h / f != ch / k || (w == cw && h == ch)) continue;
        storage(kRenderbuffer, uint32_t(fmt), cw, ch);
        std::lock_guard<std::mutex> lk(st.mu);
        if (k > 1) st.scaledRbs[key2(hc->guestSharegroup, uint32_t(name))] = k;
        else st.scaledRbs.erase(key2(hc->guestSharegroup, uint32_t(name)));
    }
    bindRb(kRenderbuffer, uint32_t(savedRb));
}
// The factor for a renderbuffer the game sizes itself: that of a scaled drawable of this size
// in the same sharegroup (a multisample buffer resolved into it, a depth buffer made again).
int drawableSizedFactor(HostContext* hc, State& st, int32_t w, int32_t h) {
    std::lock_guard<std::mutex> lk(st.mu);
    for (const auto& [key, d] : st.drawables)
        if (d.scale > 1 && uint32_t(key >> 32) == hc->guestSharegroup && d.width == w * d.scale && d.height == h * d.scale) return d.scale;
    return 1;
}
void storeRenderbuffer(Ctx& x, HostContext* hc, int32_t w, int32_t h, const std::function<void(int32_t, int32_t)>& store) {
    State& st = S(x.proc);
    const uint32_t rb = uint32_t(hgGetInt(hc, kRenderbufferBinding));
    const int k = resolutionFactor(x.proc) > 1 ? drawableSizedFactor(hc, st, w, h) : 1;
    store(w * k, h * k);
    if (!rb) return;
    std::lock_guard<std::mutex> lk(st.mu);
    const uint64_t key = key2(hc->guestSharegroup, rb);
    if (k > 1) st.scaledRbs[key] = k; else if (!st.drawables.count(key)) st.scaledRbs.erase(key);
}

// Adds a viewport (host pixels) to the used part of the drawable bound for drawing, if any.
void noteDrawableViewport(Process& p, HostContext* hc, int32_t vx, int32_t vy, int32_t vw, int32_t vh) {
    State& st = S(p);
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (st.drawables.empty()) return;
    }
    auto attachmentParam = hc->fn.glGetFramebufferAttachmentParameteriv
        ? hc->fn.glGetFramebufferAttachmentParameteriv : hc->fn.glGetFramebufferAttachmentParameterivOES;
    if (!attachmentParam || vw <= 0 || vh <= 0 || hgGetInt(hc, kFramebufferBinding) == 0) return;
    int32_t type = 0, name = 0;
    {
        GuestErrorScope quiet(hc);
        attachmentParam(kFramebuffer, kColorAttachment0, kFbAttachmentObjectType, &type);
        if (uint32_t(type) != kRenderbuffer) return;
        attachmentParam(kFramebuffer, kColorAttachment0, kFbAttachmentObjectName, &name);
    }
    std::lock_guard<std::mutex> lk(st.mu);
    auto it = st.drawables.find(key2(hc->guestSharegroup, uint32_t(name)));
    if (it == st.drawables.end() || !it->second.layer) return;
    Drawable& d = it->second;
    const int x0 = std::clamp(vx, 0, d.width), y0 = std::clamp(vy, 0, d.height);
    const int x1 = std::clamp(vx + vw, 0, d.width), y1 = std::clamp(vy + vh, 0, d.height);
    if (x1 <= x0 || y1 <= y0) return;
    if (d.used[2] < 0) { d.used[0] = x0; d.used[1] = y0; d.used[2] = x1; d.used[3] = y1; return; }
    d.used[0] = std::min(d.used[0], x0); d.used[1] = std::min(d.used[1], y0);
    d.used[2] = std::max(d.used[2], x1); d.used[3] = std::max(d.used[3], y1);
}

void hg_glViewport(Ctx& x, int32_t a_x, int32_t a_y, int32_t a_width, int32_t a_height) {
    if (HostContext* hc = hgCurrent(x)) {
        hc->guestViewport[0] = a_x; hc->guestViewport[1] = a_y; hc->guestViewport[2] = a_width; hc->guestViewport[3] = a_height;
        hc->viewportSet = true;
        const int k = currentFramebufferScale(x.proc, hc);
        hc->appliedScale = k;
        a_x *= k; a_y *= k; a_width *= k; a_height *= k;
        noteDrawableViewport(x.proc, hc, a_x, a_y, a_width, a_height);
    }
    maybeGrowHostDrawable(x, a_width, a_height);
    hg_glViewportGenerated(x, a_x, a_y, a_width, a_height);
}
void hg_glScissor(Ctx& x, int32_t a_x, int32_t a_y, int32_t a_width, int32_t a_height) {
    if (HostContext* hc = hgCurrent(x)) {
        hc->guestScissor[0] = a_x; hc->guestScissor[1] = a_y; hc->guestScissor[2] = a_width; hc->guestScissor[3] = a_height;
        hc->scissorSet = true;
        const int k = currentFramebufferScale(x.proc, hc);
        a_x *= k; a_y *= k; a_width *= k; a_height *= k;
    }
    hg_glScissorGenerated(x, a_x, a_y, a_width, a_height);
}
// Re-scales the host's viewport and scissor box after the bound framebuffer, or its scale, changed.
void reapplyScaledViewport(Process& p, HostContext* hc) {
    if (!hc || (!hc->viewportSet && !hc->scissorSet)) return;
    const int k = currentFramebufferScale(p, hc);
    if (k == hc->appliedScale) return;
    hc->appliedScale = k;
    GuestErrorScope quiet(hc);
    if (hc->viewportSet && hc->fn.glViewport)
        hc->fn.glViewport(hc->guestViewport[0] * k, hc->guestViewport[1] * k, hc->guestViewport[2] * k, hc->guestViewport[3] * k);
    if (hc->scissorSet && hc->fn.glScissor)
        hc->fn.glScissor(hc->guestScissor[0] * k, hc->guestScissor[1] * k, hc->guestScissor[2] * k, hc->guestScissor[3] * k);
}
void hg_glPointSize(Ctx& x, float size) {
    HostContext* hc = hgCurrent(x);
    hg_glPointSizeGenerated(x, hc ? size * float(currentFramebufferScale(x.proc, hc)) : size);
}
void hg_glLineWidth(Ctx& x, float width) {
    HostContext* hc = hgCurrent(x);
    hg_glLineWidthGenerated(x, hc ? width * float(currentFramebufferScale(x.proc, hc)) : width);
}
static void unscaleRenderbufferParam(Ctx& x, uint32_t pname, GuestPtr params) {
    if ((pname != kRenderbufferWidth && pname != kRenderbufferHeight) || !params) return;
    HostContext* hc = hgCurrent(x);
    if (!hc) return;
    const int k = scaledRb(hc, S(x.proc), uint32_t(hgGetInt(hc, kRenderbufferBinding)));
    if (k > 1) x.mem.write<int32_t>(params, x.mem.read<int32_t>(params) / k);
}
void hg_glGetRenderbufferParameteriv(Ctx& x, uint32_t target, uint32_t pname, GuestPtr params) {
    hg_glGetRenderbufferParameterivGenerated(x, target, pname, params);
    unscaleRenderbufferParam(x, pname, params);
}
void hg_glGetRenderbufferParameterivOES(Ctx& x, uint32_t target, uint32_t pname, GuestPtr params) {
    hg_glGetRenderbufferParameterivOESGenerated(x, target, pname, params);
    unscaleRenderbufferParam(x, pname, params);
}
void hg_glRenderbufferStorage(Ctx& x, uint32_t target, uint32_t format, int32_t w, int32_t h) {
    HostContext* hc = hgCurrent(x);
    if (!hc || resolutionFactor(x.proc) <= 1) { hg_glRenderbufferStorageGenerated(x, target, format, w, h); return; }
    storeRenderbuffer(x, hc, w, h, [&](int32_t sw, int32_t sh) { hg_glRenderbufferStorageGenerated(x, target, format, sw, sh); });
}
void hg_glRenderbufferStorageOES(Ctx& x, uint32_t target, uint32_t format, int32_t w, int32_t h) {
    HostContext* hc = hgCurrent(x);
    if (!hc || resolutionFactor(x.proc) <= 1) { hg_glRenderbufferStorageOESGenerated(x, target, format, w, h); return; }
    storeRenderbuffer(x, hc, w, h, [&](int32_t sw, int32_t sh) { hg_glRenderbufferStorageOESGenerated(x, target, format, sw, sh); });
}
void hg_glRenderbufferStorageMultisampleAPPLE(Ctx& x, uint32_t target, int32_t samples, uint32_t format, int32_t w, int32_t h) {
    HostContext* hc = hgCurrent(x);
    if (!hc || resolutionFactor(x.proc) <= 1) { hg_glRenderbufferStorageMultisampleAPPLEGenerated(x, target, samples, format, w, h); return; }
    storeRenderbuffer(x, hc, w, h, [&](int32_t sw, int32_t sh) { hg_glRenderbufferStorageMultisampleAPPLEGenerated(x, target, samples, format, sw, sh); });
}
void hg_glRenderbufferStorageMultisample(Ctx& x, uint32_t target, int32_t samples, uint32_t format, int32_t w, int32_t h) {
    HostContext* hc = hgCurrent(x);
    if (!hc || resolutionFactor(x.proc) <= 1) { hg_glRenderbufferStorageMultisampleGenerated(x, target, samples, format, w, h); return; }
    storeRenderbuffer(x, hc, w, h, [&](int32_t sw, int32_t sh) { hg_glRenderbufferStorageMultisampleGenerated(x, target, samples, format, sw, sh); });
}
void hg_glDeleteFramebuffers(Ctx& x, int32_t n, GuestPtr names) {
    hg_glDeleteFramebuffersGenerated(x, n, names);
    reapplyScaledViewport(x.proc, hgCurrent(x));   // the bound one may be gone
}
void hg_glDeleteFramebuffersOES(Ctx& x, int32_t n, GuestPtr names) {
    hg_glDeleteFramebuffersOESGenerated(x, n, names);
    reapplyScaledViewport(x.proc, hgCurrent(x));
}
// No picture is as large as this, or as far away: the driver has the answer to that, and no memory is taken for it here.
bool beyondPictures(int32_t x, int32_t y, int32_t w, int32_t h) {
    const auto far = [](int32_t v) { return v < -kMaxDrawableFallback || v > kMaxDrawableFallback; };
    return far(x) || far(y) || far(w) || far(h);
}
// How many bytes one pixel has in memory, 0 for what isn't known here.
int pixelBytes(uint32_t format, uint32_t type) {
    if (type == kUnsignedByte) return format == 0x1908 || format == 0x80E1 ? 4 : format == 0x1907 ? 3 : format == 0x190A ? 2 : format == 0x1906 || format == 0x1909 ? 1 : 0;
    return type == 0x8363 || type == 0x8033 || type == 0x8034 ? 2 : 0;   // 565, 4444, 5551
}
// Reading back a scaled framebuffer: read the larger area and shrink it to what the game asked
// for (averaged for 8-bit RGBA, nearest pixel for other formats).
void hg_glReadPixels(Ctx& x, int32_t rx, int32_t ry, int32_t w, int32_t h, uint32_t format, uint32_t type, GuestPtr pixels) {
    HostContext* hc = hgCurrent(x);
    readsPicture(hc);
    const int k = hc ? currentFramebufferScale(x.proc, hc, true) : 1;
    if (k <= 1 || w <= 0 || h <= 0 || !pixels || beyondPictures(rx, ry, w, h)) { hg_glReadPixelsGenerated(x, rx, ry, w, h, format, type, pixels); return; }
    int bpp = 0;
    bpp = pixelBytes(format, type);
    if (!bpp || !hc->fn.glReadPixels) { hg_glReadPixelsGenerated(x, rx * k, ry * k, w, h, format, type, pixels); return; }
    const int32_t bw = w * k, bh = h * k;
    const int64_t bigStride = (int64_t(bw) * bpp + 3) / 4 * 4;
    std::vector<uint8_t> big(size_t(bigStride * bh)), out(size_t(w) * size_t(h) * size_t(bpp));
    int64_t outStride = 0, outStart = 0;   // where the game wants its rows
    {
        std::optional<TightPack> tight;
        { GuestErrorScope quiet(hc); tight.emplace(hc); }   // only that: if the read fails, the game is to hear of it
        const int64_t align = std::max(1, tight->was[0]);
        outStride = (int64_t(tight->was[1] > 0 ? tight->was[1] : w) * bpp + align - 1) / align * align;
        outStart = int64_t(tight->was[2]) * outStride + int64_t(tight->was[3]) * bpp;
        hc->fn.glReadPixels(rx * k, ry * k, bw, bh, format, type, big.data());
    }
    const bool average = bpp == 4 && type == kUnsignedByte;
    for (int32_t yy = 0; yy < h; ++yy)
        for (int32_t xx = 0; xx < w; ++xx) {
            uint8_t* dst = out.data() + (int64_t(yy) * w + xx) * bpp;
            if (!average) {
                std::memcpy(dst, big.data() + int64_t(yy * k) * bigStride + int64_t(xx * k) * bpp, size_t(bpp));
                continue;
            }
            uint32_t sum[4] = {};
            for (int dy = 0; dy < k; ++dy)
                for (int dx = 0; dx < k; ++dx) {
                    const uint8_t* src = big.data() + int64_t(yy * k + dy) * bigStride + int64_t(xx * k + dx) * 4;
                    for (int c = 0; c < 4; ++c) sum[c] += src[c];
                }
            for (int c = 0; c < 4; ++c) dst[c] = uint8_t(sum[c] / uint32_t(k * k));
        }
    const size_t row = size_t(w) * size_t(bpp);
    uint32_t fault = 0;
    for (int32_t yy = 0; yy < h; ++yy)
        if (!x.mem.copyInWritable(pixels + uint32_t(outStart + yy * outStride), out.data() + size_t(yy) * row, row, fault)) break;
}

// ------------------------------------------------------------- hand wrappers ---

// Hand-written GL functions check for errors when they return, like the generated ones:
// otherwise a failing call's error is reported on the next checked call (a phone report
// once showed glBindTexture(GL_TEXTURE_2D, 0) failing, for an error glTexImage2D raised).
struct HgCheckOnReturn {
    Ctx& x;
    HostContext* hc;
    const char* name;
    ~HgCheckOnReturn() {
        if (hc && (hgDebug || hc->trace)) hgAfter(x, hc, name, [] { return std::string("..."); });
    }
};
#define HG_CHECK_ON_RETURN(name) HgCheckOnReturn hgCheckOnReturn_{x, hc, name};
#define HG_BEGIN(name, ...)                                   \
    HostContext* hc = hgCurrent(x);                           \
    if (!hc || !hc->fn.name) { hgMissing(x, hc, #name); return __VA_ARGS__; } \
    HG_CHECK_ON_RETURN(#name)


void hg_glGetIntegerv(Ctx& x, uint32_t pname, GuestPtr data) {
    HG_BEGIN(glGetIntegerv)
    auto* out = static_cast<int32_t*>(HG_PTR(x, data));
    if (!out) return;
    // PVRTC is decoded on upload when the driver lacks it, so it is always offered.
    if (pname == kNumCompressedTextureFormats || pname == kCompressedTextureFormats) {
        int32_t n = 0;
        hc->fn.glGetIntegerv(kNumCompressedTextureFormats, &n);
        std::vector<int32_t> fmts(size_t(std::max(n, 0)));
        if (n > 0) hc->fn.glGetIntegerv(kCompressedTextureFormats, fmts.data());
        for (uint32_t f : {kPvrtcRgb4, kPvrtcRgb2, kPvrtcRgba4, kPvrtcRgba2})
            if (UIKit::offersPvrtc(x.proc) && std::find(fmts.begin(), fmts.end(), int32_t(f)) == fmts.end()) fmts.push_back(int32_t(f));
        if (pname == kNumCompressedTextureFormats) *out = int32_t(fmts.size());
        else std::memcpy(out, fmts.data(), fmts.size() * 4);
        return;
    }
    if (pname == 0x821D) { *out = int32_t(UIKit::glExtensions(x).size()); return; }   // GL_NUM_EXTENSIONS: glGetStringi's
    if (hc->api >= 3 && (pname == 0x821B || pname == 0x821C)) { *out = pname == 0x821B ? 3 : 0; return; }   // GL_MAJOR_VERSION, GL_MINOR_VERSION: as in glGetString
    hc->fn.glGetIntegerv(pname, out);
    if (pname == 0x0BA2 || pname == 0x0C10) {   // GL_VIEWPORT, GL_SCISSOR_BOX: what the game set, in its own pixels
        const bool vp = pname == 0x0BA2;
        if (vp ? hc->viewportSet : hc->scissorSet) std::memcpy(out, vp ? hc->guestViewport : hc->guestScissor, 16);
        else if (const int k = currentFramebufferScale(x.proc, hc); k > 1) for (int i = 0; i < 4; ++i) out[i] /= k;
    }
    if (pname == kMaxTextureSize) *out = std::min(*out, 4096);   // what iOS devices of this era report
    if (pname == 0x8DF9 /*GL_NUM_SHADER_BINARY_FORMATS*/) *out = 0;
    // iPhone 5-era limits, never above what the host can actually do.
    if (pname == 0x8D57 /*GL_MAX_SAMPLES_APPLE*/) *out = std::min(*out, 4);
    if (pname == 0x851C /*GL_MAX_CUBE_MAP_TEXTURE_SIZE*/) *out = std::min(*out, 4096);
    if (pname == 0x8B4C /*GL_MAX_VERTEX_ATTRIBS*/) *out = std::min(*out, 16);
    if (pname == 0x8872 /*GL_MAX_TEXTURE_IMAGE_UNITS*/) *out = std::min(*out, 8);

    if (pname == kImplementationColorReadType) *out = kUnsignedByte;
    if (pname == kImplementationColorReadFormat) *out = kRgba;
}

static bool hostHasCompressedFormat(HostContext* hc, uint32_t format) {
    if (!hc->fn.glGetIntegerv) return false;
    int32_t n = 0;
    hc->fn.glGetIntegerv(kNumCompressedTextureFormats, &n);
    if (n <= 0) return false;
    std::vector<int32_t> fmts(static_cast<size_t>(n));
    hc->fn.glGetIntegerv(kCompressedTextureFormats, fmts.data());
    return std::find(fmts.begin(), fmts.end(), int32_t(format)) != fmts.end();
}

int currentApi(Ctx& x) {
    const auto* hc = enabled(x.proc) ? currentHostContext() : nullptr;
    return hc ? hc->api : 0;
}

std::optional<CompressedTextureSupport> compressedTextureSupport(Ctx& x, uint32_t format) {
    auto* hc = hgCurrent(x);
    if (!hc) return std::nullopt;
    const auto getString = reinterpret_cast<const uint8_t* (*)(uint32_t)>(x.proc.config().hostGL->proc(hc->handle, "glGetString"));
    const char* version = getString ? reinterpret_cast<const char*>(getString(0x1F02 /*GL_VERSION*/)) : nullptr;
    constexpr std::string_view es = "OpenGL ES ";
    const std::string_view profile = version ? version : "";
    const bool es3 = profile.starts_with(es) && profile.size() > es.size() && profile[es.size()] >= '3';
    bool unpackSubimage = hc->desktop || es3;
    if (!unpackSubimage && getString) {
        const char* extensions = reinterpret_cast<const char*>(getString(0x1F03 /*GL_EXTENSIONS*/));
        std::string_view remaining = extensions ? extensions : "";
        while (!remaining.empty()) {
            const auto sep = remaining.find(' ');
            if (remaining.substr(0, sep) == "GL_EXT_unpack_subimage") {
                unpackSubimage = true;
                break;
            }
            if (sep == std::string_view::npos) break;
            remaining.remove_prefix(sep + 1);
        }
    }
    // ETC2 and EAC are core in GLES 3, including drivers that omit core formats from the list.
    const bool core = es3 && format >= 0x9270 && format <= 0x9279;
    return CompressedTextureSupport{hc->fn.glCompressedTexImage2D && (core || hostHasCompressedFormat(hc, format)),
                                    unpackSubimage, hc->desktop || es3};
}

static bool isPvrtc(uint32_t f) { return f >= kPvrtcRgb4 && f <= kPvrtcRgba2; }

// "Catch pictures" (PictureCatcher.hpp). True: the texture has the player's picture now, and the game's isn't needed.
static bool catches(Ctx& x, HostContext* hc, uint32_t target, int32_t level, int32_t width, int32_t height, uint32_t internalformat, uint32_t format, uint32_t type,
                    size_t bytes, GuestPtr data, bool part = false, bool whole = false) {
    if (target != 0x0DE1 || level < 0 || width <= 0 || height <= 0) return false;
    const uint32_t name = uint32_t(hgGetInt(hc, 0x8069));   // TEXTURE_BINDING_2D
    if (!name) return false;
    if (x.proc.corruptor().enabled() && level == 0) {
        if (part) x.proc.glitcher().changesTexture(hc, name);
        else x.proc.glitcher().uploadsTexture(hc, name, width, height, data != 0);
    }
    PictureCatcher::Upload up{level, width, height, internalformat, format, type, nullptr, bytes};
    if (format) {
        const int pixel = pixelBytes(format, type);
        const int32_t align = std::max(1, hgGetInt(hc, 0x0CF5));
        const size_t row = (size_t(width) * size_t(pixel) + size_t(align) - 1) / size_t(align) * size_t(align);
        up.bytes = pixel ? row * size_t(height - 1) + size_t(width) * size_t(pixel) : 0;   // 0: numbers and depths, no picture
    }
    if (data && up.bytes && !(hc->api == 3 && hgGetInt(hc, 0x88EF))) up.data = static_cast<const uint8_t*>(x.mem.host(data));
    return part ? x.proc.pictures().uploadsPart(hc, name, whole, up) : x.proc.pictures().uploads(hc, name, up);
}
void hg_glCompressedTexImage2D(Ctx& x, uint32_t target, int32_t level, uint32_t internalformat, int32_t width, int32_t height,
                               int32_t border, int32_t imageSize, GuestPtr data) {
    HG_BEGIN(glCompressedTexImage2D)
    if (target == 0x0DE1 && level == 0 && resolutionFactor(x.proc) > 1) forgetTexture(x.proc, hc, uint32_t(hgGetInt(hc, 0x8069)));
    if (catches(x, hc, target, level, width, height, internalformat, 0, 0, size_t(std::max(imageSize, 0)), data)) return;
    if (isPvrtc(internalformat) && !hostHasCompressedFormat(hc, internalformat) && hc->fn.glTexImage2D) {
        const bool twoBpp = internalformat == kPvrtcRgb2 || internalformat == kPvrtcRgba2;
        const bool alpha = internalformat == kPvrtcRgba4 || internalformat == kPvrtcRgba2;
        std::vector<uint8_t> rgba;
        if (!data || !Graphics::decodePvrtc(x.mem.host(data), size_t(imageSize), width, height, twoBpp, alpha, rgba))
            rgba.assign(size_t(std::max(width, 1)) * size_t(std::max(height, 1)) * 4, 0);
        hc->fn.glTexImage2D(target, level, int32_t(kRgba), width, height, border, kRgba, kUnsignedByte, rgba.data());
        return;
    }
    hc->fn.glCompressedTexImage2D(target, level, internalformat, width, height, border, imageSize, HG_PTR(x, data));
}
void hg_glCompressedTexSubImage2D(Ctx& x, uint32_t target, int32_t level, int32_t xo, int32_t yo, int32_t width, int32_t height,
                                  uint32_t format, int32_t imageSize, GuestPtr data) {
    HG_BEGIN(glCompressedTexSubImage2D)
    if (catches(x, hc, target, level, width, height, format, 0, 0, size_t(std::max(imageSize, 0)), data, true, xo == 0 && yo == 0)) return;
    if (isPvrtc(format) && !hostHasCompressedFormat(hc, format) && hc->fn.glTexSubImage2D) {
        const bool twoBpp = format == kPvrtcRgb2 || format == kPvrtcRgba2;
        const bool alpha = format == kPvrtcRgba4 || format == kPvrtcRgba2;
        std::vector<uint8_t> rgba;
        if (!data || !Graphics::decodePvrtc(x.mem.host(data), size_t(imageSize), width, height, twoBpp, alpha, rgba))
            rgba.assign(size_t(std::max(width, 1)) * size_t(std::max(height, 1)) * 4, 0);
        hc->fn.glTexSubImage2D(target, level, xo, yo, width, height, kRgba, kUnsignedByte, rgba.data());
        return;
    }
    hc->fn.glCompressedTexSubImage2D(target, level, xo, yo, width, height, format, imageSize, HG_PTR(x, data));
}

// APPLE_texture_format_BGRA8888 allows internalformat GL_RGBA with format GL_BGRA;
// EXT_texture_format_BGRA8888 (Mesa ES) wants GL_BGRA for both.
static thread_local bool remakingTexture = false;   // reconcileScaledTextures' own uploads
void hg_glTexImage2D(Ctx& x, uint32_t target, int32_t level, int32_t internalformat, int32_t width, int32_t height,
                     int32_t border, uint32_t format, uint32_t type, GuestPtr pixels) {
    HG_BEGIN(glTexImage2D)
    if (!remakingTexture && level == 0 && target == 0x0DE1 && resolutionFactor(x.proc) > 1) {
        const uint32_t tex = uint32_t(hgGetInt(hc, 0x8069 /*TEXTURE_BINDING_2D*/));
        if (tex) {
            State& st = S(x.proc);
            std::lock_guard<std::mutex> lk(st.mu);
            st.textures[key2(hc->guestSharegroup, tex)] = {width, height, internalformat, format, type, 1, !pixels};
        }
    }
    if (!remakingTexture && catches(x, hc, target, level, width, height, uint32_t(internalformat), format, type, 0, pixels)) return;
    // Formats an iOS 5-9 driver took by their ES 2 names and a newer driver may refuse. The call
    // is made as the guest made it; if the driver refuses, it is made again in the form below.
    //  - Depth textures (OES_depth_texture, OES_packed_depth_stencil): the sized format.
    //    Minecraft: Story Mode on the phone was all black without it.
    //  - BGRA pixels: Apple's driver wants internal format RGBA, others BGRA. Unreal Engine 3
    //    and Unity both pass BGRA for both; the phone answered INVALID_ENUM and the texture
    //    stayed empty (Goat Simulator's black HUD).
    //  - Half-float and float textures (OES_texture_half_float, OES_texture_float): the sized
    //    format, and for half floats the ES 3 type. Story Mode's 3D scenes render into these.
    // What a context accepted is remembered, so only the first such upload is asked twice.
    int32_t altInternal = 0;
    uint32_t altType = type;
    enum { None, Depth, Bgra, HalfFloat, Float } kind = None;
    if (internalformat == 0x84F9 /*DEPTH_STENCIL*/ && type == 0x84FA /*UNSIGNED_INT_24_8*/) { kind = Depth; altInternal = 0x88F0; }       // DEPTH24_STENCIL8
    else if (internalformat == 0x1902 /*DEPTH_COMPONENT*/ && type == 0x1403 /*UNSIGNED_SHORT*/) { kind = Depth; altInternal = 0x81A5; }  // DEPTH_COMPONENT16
    else if (internalformat == 0x1902 && type == 0x1405 /*UNSIGNED_INT*/) { kind = Depth; altInternal = 0x81A6; }                        // DEPTH_COMPONENT24
    else if (format == kBgra && (internalformat == int32_t(kRgba) || internalformat == int32_t(kBgra))) {
        kind = Bgra;
        altInternal = internalformat == int32_t(kRgba) ? int32_t(kBgra) : int32_t(kRgba);
        if (hc->desktop) { internalformat = int32_t(kRgba); kind = None; }   // desktop GL has no BGRA internal format
        else if (hc->bgraInternal) { internalformat = hc->bgraInternal; kind = None; }
    } else if (type == kHalfFloatOes && (internalformat == int32_t(kRgba) || internalformat == 0x1907 /*RGB*/)) {
        kind = HalfFloat;
        altInternal = internalformat == int32_t(kRgba) ? 0x881A /*RGBA16F*/ : 0x881B /*RGB16F*/;
        altType = kHalfFloat;
        if (hc->halfFloatSized == 1) { internalformat = altInternal; type = altType; kind = None; }
        else if (hc->halfFloatSized == 0) kind = None;
    } else if (type == 0x1406 /*FLOAT*/ && (internalformat == int32_t(kRgba) || internalformat == 0x1907)) {
        kind = Float;
        altInternal = internalformat == int32_t(kRgba) ? 0x8814 /*RGBA32F*/ : 0x8815 /*RGB32F*/;
        if (hc->floatSized == 1) { internalformat = altInternal; kind = None; }
        else if (hc->floatSized == 0) kind = None;
    }
    if (kind != None && !hc->desktop && hc->fn.glGetError) {
        const uint32_t pending = hc->fn.glGetError();   // the guest's own earlier error, kept for it
        if (pending && !hc->guestError) hc->guestError = pending;
        hc->fn.glTexImage2D(target, level, internalformat, width, height, border, format, type, HG_PTR(x, pixels));
        const uint32_t refused = hc->fn.glGetError();
        bool usedAlt = false;
        if (refused) {
            for (int i = 0; i < 8 && hc->fn.glGetError(); ++i) {}
            hc->fn.glTexImage2D(target, level, altInternal, width, height, border, format, altType, HG_PTR(x, pixels));
            if (hc->fn.glGetError()) {   // neither form: the guest sees the first refusal
                for (int i = 0; i < 8 && hc->fn.glGetError(); ++i) {}
                if (!hc->guestError) hc->guestError = refused;
                x.proc.perf().glErrors++;
                if (hgDebug || hc->trace) {
                    char code[16];
                    std::snprintf(code, sizeof code, "0x%04x", refused);
                    // Keyed by format and type, so each refused kind of texture is reported.
                    x.proc.noteGLError(std::string("glTexImage2D ") + hgArgs(uint32_t(internalformat), format, type) + " -> " + code + (hc->implicitWorker ? " [worker]" : " [main]"),
                                       "glTexImage2D(" + hgArgs(target, level, internalformat, width, height, border, format, type, pixels) +
                                       ") -> " + code + (hc->implicitWorker ? " [worker]" : " [main]") + " (the other form of this format was refused too)");
                }
                return;
            }
            usedAlt = true;
        }
        if (kind == Bgra) hc->bgraInternal = usedAlt ? altInternal : internalformat;
        else if (kind == HalfFloat) hc->halfFloatSized = usedAlt ? 1 : 0;
        else if (kind == Float) hc->floatSized = usedAlt ? 1 : 0;
        return;
    }
    hc->fn.glTexImage2D(target, level, internalformat, width, height, border, format, type, HG_PTR(x, pixels));
    if (hgDebugLevel >= 2) x.proc.log(LogLevel::Debug, "GL glTexImage2D(" + hgArgs(target, level, internalformat, width, height, border, format, type, pixels) + ")");
    if ((hgDebug || hc->trace) && hc->fn.glGetError) {
        // A refused upload leaves a texture that samples black: report each format and type once,
        // not only the first refused upload.
        const uint32_t e = hc->fn.glGetError();
        if (e) {
            if (!hc->guestError) hc->guestError = e;
            x.proc.perf().glErrors++;
            char code[16];
            std::snprintf(code, sizeof code, "0x%04x", e);
            x.proc.noteGLError(std::string("glTexImage2D ") + hgArgs(uint32_t(internalformat), format, type) + " -> " + code + (hc->implicitWorker ? " [worker]" : " [main]"),
                               "glTexImage2D(" + hgArgs(target, level, internalformat, width, height, border, format, type, pixels) + ") -> " + code +
                               (hc->implicitWorker ? " [worker]" : " [main]"));
        }
    }
}
// What the game puts into a texture that grew for a copy of the screen: each of its pixels is k by k there.
bool enlargesPart(Ctx& x, HostContext* hc, uint32_t name, int32_t xo, int32_t yo, int32_t w, int32_t h, uint32_t format, uint32_t type, GuestPtr pixels) {
    const State::TexInfo info = textureInfo(x.proc, hc, name);
    const int k = info.scale, bytes = pixelBytes(format, type);
    if (k <= 1 || w <= 0 || h <= 0 || !pixels || !bytes) return false;
    if (!fits(hc, info, xo, yo, w, h)) return true;
    std::optional<TightUnpack> tight;
    { GuestErrorScope quiet(hc); tight.emplace(hc); }
    if (tight->buffer) return false;   // they come out of a buffer of the chip's
    const int64_t align = std::max(1, tight->was[0]), stride = (int64_t(tight->was[1] > 0 ? tight->was[1] : w) * bytes + align - 1) / align * align;
    const int64_t start = int64_t(pixels) + tight->was[2] * stride + int64_t(tight->was[3]) * bytes;
    const size_t row = size_t(w) * size_t(k) * size_t(bytes);
    std::vector<uint8_t> own(size_t(w) * size_t(bytes)), large(row * size_t(h) * size_t(k));
    for (int32_t yy = 0; yy < h; ++yy) {
        if (!x.mem.copyOut(uint32_t(start + yy * stride), own.data(), own.size(), Memory::kProtRead)) return false;
        uint8_t* const first = large.data() + size_t(yy) * size_t(k) * row;
        for (int32_t xx = 0; xx < w * k; ++xx) std::memcpy(first + size_t(xx) * size_t(bytes), own.data() + size_t(xx / k) * size_t(bytes), size_t(bytes));
        for (int i = 1; i < k; ++i) std::memcpy(first + size_t(i) * row, first, row);
    }
    hc->fn.glTexSubImage2D(0x0DE1, 0, xo * k, yo * k, w * k, h * k, format, type, large.data());
    return true;
}
void hg_glTexSubImage2D(Ctx& x, uint32_t target, int32_t level, int32_t xo, int32_t yo, int32_t width, int32_t height,
                        uint32_t format, uint32_t type, GuestPtr pixels) {
    HG_BEGIN(glTexSubImage2D)
    if (catches(x, hc, target, level, width, height, 0, format, type, 0, pixels, true, xo == 0 && yo == 0)) return;
    if (target == 0x0DE1 && resolutionFactor(x.proc) > 1) {
        const uint32_t name = uint32_t(hgGetInt(hc, 0x8069));
        noLongerBlank(x.proc, hc, name);
        if (level == 0 && enlargesPart(x, hc, name, xo, yo, width, height, format, type, pixels)) return;
    }
    // A half-float texture created in its sized form takes the ES 3 name of the type.
    if (type == kHalfFloatOes && hc->halfFloatSized == 1) type = kHalfFloat;
    hc->fn.glTexSubImage2D(target, level, xo, yo, width, height, format, type, HG_PTR(x, pixels));
}

void hg_glOrthof(Ctx& x, float l, float r, float b, float t, float n, float f) {
    HostContext* hc = hgCurrent(x);
    HG_CHECK_ON_RETURN("glOrthof")
    if (hc && hc->fn.glOrthof) hc->fn.glOrthof(l, r, b, t, n, f);
    else if (hc && hc->fn.glOrtho) hc->fn.glOrtho(l, r, b, t, n, f);
    else hgMissing(x, hc, "glOrthof");
}
void hg_glFrustumf(Ctx& x, float l, float r, float b, float t, float n, float f) {
    HostContext* hc = hgCurrent(x);
    HG_CHECK_ON_RETURN("glFrustumf")
    if (hc && hc->fn.glFrustumf) hc->fn.glFrustumf(l, r, b, t, n, f);
    else if (hc && hc->fn.glFrustum) hc->fn.glFrustum(l, r, b, t, n, f);
    else hgMissing(x, hc, "glFrustumf");
}
void hg_glClipPlanef(Ctx& x, uint32_t plane, GuestPtr eq) {
    HostContext* hc = hgCurrent(x);
    HG_CHECK_ON_RETURN("glClipPlanef")
    if (!hc || !eq) return;
    if (hc->fn.glClipPlanef) { hc->fn.glClipPlanef(plane, x.mem.host(eq)); return; }
    if (!hc->fn.glClipPlane) { hgMissing(x, hc, "glClipPlanef"); return; }
    double d[4];
    for (int i = 0; i < 4; ++i) d[i] = x.mem.read<float>(eq + uint32_t(i) * 4);
    hc->fn.glClipPlane(plane, d);
}
void hg_glGetClipPlanef(Ctx& x, uint32_t plane, GuestPtr eq) {
    HostContext* hc = hgCurrent(x);
    HG_CHECK_ON_RETURN("glGetClipPlanef")
    if (!hc || !eq) return;
    if (hc->fn.glGetClipPlanef) { hc->fn.glGetClipPlanef(plane, x.mem.host(eq)); return; }
    if (!hc->fn.glGetClipPlane) { hgMissing(x, hc, "glGetClipPlanef"); return; }
    double d[4] = {};
    hc->fn.glGetClipPlane(plane, d);
    for (int i = 0; i < 4; ++i) x.mem.write<float>(eq + uint32_t(i) * 4, float(d[i]));
}

void hg_glGetPointerv(Ctx& x, uint32_t pname, GuestPtr out) {
    HG_BEGIN(glGetPointerv)
    void* p = nullptr;
    hc->fn.glGetPointerv(pname, &p);
    if (out) x.mem.write<uint32_t>(out, toGuest(x, p));
}
void hg_glGetVertexAttribPointerv(Ctx& x, uint32_t index, uint32_t pname, GuestPtr out) {
    HG_BEGIN(glGetVertexAttribPointerv)
    void* p = nullptr;
    hc->fn.glGetVertexAttribPointerv(index, pname, &p);
    if (out) x.mem.write<uint32_t>(out, toGuest(x, p));
}

// Arrays of C strings: 32-bit pointers in the game, 64-bit ones in the driver.
static std::vector<const char*> hostNames(Ctx& x, GuestPtr names, int32_t count) {
    std::vector<const char*> out;
    for (int32_t i = 0; names && i < count && i < 4096; ++i) out.push_back(static_cast<const char*>(HG_PTR(x, x.mem.read<uint32_t>(names + uint32_t(i) * 4))));
    return out;
}
void hg_glGetUniformIndices(Ctx& x, uint32_t program, int32_t count, GuestPtr names, GuestPtr indices) {
    HG_BEGIN(glGetUniformIndices)
    const auto all = hostNames(x, names, count);
    hc->fn.glGetUniformIndices(program, int32_t(all.size()), all.data(), HG_PTR(x, indices));
}
void hg_glTransformFeedbackVaryings(Ctx& x, uint32_t program, int32_t count, GuestPtr names, uint32_t mode) {
    HG_BEGIN(glTransformFeedbackVaryings)
    const auto all = hostNames(x, names, count);
    hc->fn.glTransformFeedbackVaryings(program, int32_t(all.size()), all.data(), mode);
}

// glShaderSource(shader, count, const char** strings, const GLint* lengths):
// the string array holds guest pointers.
void hg_glShaderSource(Ctx& x, uint32_t shader, int32_t count, GuestPtr strings, GuestPtr lengths) {
    HG_BEGIN(glShaderSource)
    if (count < 0 || count > 4096) return;
    std::string fullSource;
    for (int32_t i = 0; i < count; ++i) {
        const uint32_t s = x.mem.read<uint32_t>(strings + uint32_t(i) * 4);
        const char* p = s ? reinterpret_cast<const char*>(x.mem.host(s)) : "";
        const int32_t len = lengths ? x.mem.read<int32_t>(lengths + uint32_t(i) * 4) : -1;
        if (len >= 0) fullSource.append(p, size_t(len));
        else fullSource.append(p);
    }

    if (const char* dbg = std::getenv("HVM_SHADER_DEBUG"); dbg && *dbg && *dbg != '0') {
        // The first bytes as the guest sent them (escaped), to tell a malformed source from GLSL
        // the driver doesn't accept.
        std::string head;
        for (unsigned char ch : fullSource.substr(0, 96)) {
            if (ch >= 32 && ch < 127) head.push_back(char(ch));
            else { char b[8]; std::snprintf(b, sizeof b, "\\x%02x", ch); head += b; }
        }
        x.proc.log(LogLevel::Info, "GPU: shader " + std::to_string(shader) + " source (" + std::to_string(fullSource.size()) +
                                       " bytes, " + std::to_string(count) + " strings) begins: " + head);
    }
    fullSource = Shader::normalizeMobileSource(fullSource);

    // Mesa and desktop GLSL reject duplicate #define directives without an intervening #undef,
    // whereas mobile PowerVR/Apple drivers allow redefinitions. Automatically insert #undef.
    std::string processed;
    processed.reserve(fullSource.size() + 64);
    std::unordered_set<std::string> definedMacros;
    size_t lineStart = 0;
    while (lineStart < fullSource.size()) {
        size_t lineEnd = fullSource.find('\n', lineStart);
        if (lineEnd == std::string::npos) lineEnd = fullSource.size();
        std::string_view line(fullSource.data() + lineStart, lineEnd - lineStart);
        size_t p = 0;
        while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
        if (p < line.size() && line[p] == '#') {
            ++p;
            while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
            if (line.substr(p, 6) == "define") {
                p += 6;
                while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
                size_t nameStart = p;
                while (p < line.size() && (std::isalnum(uint8_t(line[p])) || line[p] == '_')) ++p;
                if (p > nameStart) {
                    std::string name(line.substr(nameStart, p - nameStart));
                    if (definedMacros.count(name)) {
                        processed += "#undef " + name + "\n";
                    } else {
                        definedMacros.insert(name);
                    }
                }
            } else if (line.substr(p, 5) == "undef") {
                p += 5;
                while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
                size_t nameStart = p;
                while (p < line.size() && (std::isalnum(uint8_t(line[p])) || line[p] == '_')) ++p;
                if (p > nameStart) definedMacros.erase(std::string(line.substr(nameStart, p - nameStart)));
            }
        }
        processed.append(line);
        if (lineEnd < fullSource.size()) processed += '\n';
        lineStart = lineEnd + 1;
    }

    const char* pSrc = processed.c_str();
    const int32_t pLen = int32_t(processed.size());
    hc->fn.glShaderSource(shader, 1, &pSrc, &pLen);
    if (const char* dir = std::getenv("HVM_GL_DUMP_SHADERS")) {
        std::string path = std::string(dir) + "/shader-" + std::to_string(shader) + ".glsl";
        if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fwrite(processed.data(), 1, processed.size(), f);
            std::fclose(f);
        }
    }
}

// Shader compile / link: the driver's log goes to ours when it fails, since a
// failing shader is the usual cause of missing geometry.
void hg_glCompileShader(Ctx& x, uint32_t shader) {
    HG_BEGIN(glCompileShader)
    hc->fn.glCompileShader(shader);
    int32_t ok = 1;
    if (hc->fn.glGetShaderiv) hc->fn.glGetShaderiv(shader, 0x8B81 /*COMPILE_STATUS*/, &ok);
    if (ok || !hc->fn.glGetShaderInfoLog) return;
    char log[2048] = {};
    int32_t n = 0;
    hc->fn.glGetShaderInfoLog(shader, int32_t(sizeof log) - 1, &n, log);
    x.proc.log(LogLevel::Warning, std::string("GPU: shader ") + std::to_string(shader) + " failed to compile: " + log);
}
void hg_glLinkProgram(Ctx& x, uint32_t program) {
    HG_BEGIN(glLinkProgram)
    hc->fn.glLinkProgram(program);
    int32_t ok = 1;
    if (hc->fn.glGetProgramiv) hc->fn.glGetProgramiv(program, 0x8B82 /*LINK_STATUS*/, &ok);
    if (ok || !hc->fn.glGetProgramInfoLog) return;
    char log[2048] = {};
    int32_t n = 0;
    hc->fn.glGetProgramInfoLog(program, int32_t(sizeof log) - 1, &n, log);
    // Some Android drivers accept different default precision in the two
    // stages. Retry only Apple's specific error, preserving the guest shaders
    // for any other program that shares them.
    auto& gl = hc->fn;
    const std::string message(log), marker = "Uniform precision mismatch '";
    const auto at = message.find(marker);
    if (x.proc.isAndroid() && at != std::string::npos && gl.glGetAttachedShaders &&
        gl.glGetShaderSource && gl.glGetShaderiv && gl.glShaderSource && gl.glCompileShader) {
        const auto begin = at + marker.size(), end = message.find('\'', begin);
        const auto name = message.substr(begin, end - begin);
        uint32_t ids[2] = {};
        int32_t count = 0;
        gl.glGetAttachedShaders(program, 2, &count, ids);
        std::string original[2], fixed[2];
        bool retry = count == 2 && end != std::string::npos;
        for (int i = 0; retry && i < 2; ++i) {
            int32_t len = 0;
            gl.glGetShaderiv(ids[i], 0x8B88, &len);
            if (len <= 1 || len > 1024 * 1024) { retry = false; break; }
            original[i].resize(len);
            int32_t written = 0;
            gl.glGetShaderSource(ids[i], len, &written, original[i].data());
            original[i].resize(written);
        }
        auto compile = [&](int i, const std::string& text) {
            const char* src = text.c_str();
            gl.glShaderSource(ids[i], 1, &src, nullptr);
            gl.glCompileShader(ids[i]);
        };
        // The finer one first: a matrix or a clock in 16 bits makes models shake. A fragment stage may not have it.
        for (const char* precision : {"highp", "mediump"}) {
            if (!retry) break;
            for (int i = 0; i < 2; ++i) fixed[i] = Shader::matchUniformPrecision(original[i], name, precision);
            if (fixed[0] == original[0] && fixed[1] == original[1]) continue;
            for (int i = 0; i < 2; ++i) compile(i, fixed[i]);
            gl.glLinkProgram(program);
            gl.glGetProgramiv(program, 0x8B82, &ok);
            for (int i = 0; i < 2; ++i) compile(i, original[i]);
            if (ok) {
                x.proc.log(LogLevel::Info, "GPU: linked after matching precision for " + name + " (" + precision + ")");
                return;
            }
        }
    }
    x.proc.log(LogLevel::Warning, std::string("GPU: program ") + std::to_string(program) + " failed to link: " + log);
}

// ----------------------------------------------------------- mapped buffers ---
// The driver's mapping is host memory the guest can't address. Hand the guest a
// shadow copy and write it back on flush / unmap.

// The buffer object bound to a target. Mappings belong to the buffer, not the target: an app
// maps one buffer, binds and maps another on the same target, then unmaps each in turn
// (Clumsy Ninja), so each must find its own shadow copy.
static uint32_t hgBoundBuffer(HostContext* hc, uint32_t target) {
    uint32_t pname = 0;
    switch (target) {
        case 0x8892: pname = 0x8894; break;   // ARRAY_BUFFER
        case 0x8893: pname = 0x8895; break;   // ELEMENT_ARRAY_BUFFER
        case 0x88EB: pname = 0x88ED; break;   // PIXEL_PACK_BUFFER
        case 0x88EC: pname = 0x88EF; break;   // PIXEL_UNPACK_BUFFER
        case 0x8F36: pname = 0x8F36; break;   // COPY_READ_BUFFER
        case 0x8F37: pname = 0x8F37; break;   // COPY_WRITE_BUFFER
        case 0x8C8E: pname = 0x8C8F; break;   // TRANSFORM_FEEDBACK_BUFFER
        case 0x8A11: pname = 0x8A28; break;   // UNIFORM_BUFFER
        default: return 0;
    }
    int32_t v[4] = {};
    if (hc->fn.glGetIntegerv) hc->fn.glGetIntegerv(pname, v);
    return uint32_t(v[0]);
}
// Whether the driver still has the bound buffer mapped. glBufferData and glDeleteBuffers end a
// mapping without glUnmapBuffer; the driver's pointer is gone then and must not be written.
static bool hgStillMapped(HostContext* hc, uint32_t target) {
    int32_t mapped = 1;
    if (hc->fn.glGetBufferParameteriv) hc->fn.glGetBufferParameteriv(target, 0x88BC /*BUFFER_MAPPED*/, &mapped);
    return mapped != 0;
}

static uint32_t mapRange(Ctx& x, HostContext* hc, uint32_t target, intptr_t offset, intptr_t length, uint32_t access) {
    const uint32_t buffer = hgBoundBuffer(hc, target);
    if (!buffer) return 0;   // nothing bound: the driver would refuse too
    if (length <= 0) {
        int32_t size = 0;
        hc->fn.glGetBufferParameteriv(target, kBufferSize, &size);
        length = size - offset;
        if (length <= 0) {
            if (hgDebugLevel >= 2) x.proc.log(LogLevel::Debug, "GL map target " + std::to_string(target) + ": buffer size " + std::to_string(size));
            return 0;
        }
    }
    void* host = nullptr;
    if (hc->fn.glMapBufferRange) host = hc->fn.glMapBufferRange(target, offset, length, access & ~uint32_t(0x8 /*INVALIDATE_BUFFER*/));
    MappedBuffer m;
    m.offset = offset;
    m.length = length;
    m.access = access;
    m.host = host;
    m.guest = x.proc.heap().allocZeroed(uint32_t(length));
    if (host && (access & kMapReadBit)) std::memcpy(x.mem.host(m.guest), host, size_t(length));
    else if (host && !(access & (0x4 | 0x8))) std::memcpy(x.mem.host(m.guest), host, size_t(length));   // keep contents unless invalidated
    if (auto old = hc->mapped.find(buffer); old != hc->mapped.end()) x.proc.heap().free(old->second.guest);   // a mapping the app never ended
    hc->mapped[buffer] = m;
    if (hgDebugLevel >= 2)
        x.proc.log(LogLevel::Debug, "GL map target " + std::to_string(target) + " +" + std::to_string(offset) + " len " +
                                        std::to_string(length) + (host ? "" : " (driver gave no mapping)"));
    return m.guest;
}

uint32_t hg_glMapBufferOES(Ctx& x, uint32_t target, uint32_t /*access: WRITE_ONLY_OES*/) {
    HostContext* hc = hgCurrent(x);
    HG_CHECK_ON_RETURN("glMapBufferOES")
    if (!hc) return 0;
    return mapRange(x, hc, target, 0, 0, kMapWriteBit);
}
uint32_t hg_glMapBufferRange(Ctx& x, uint32_t target, int32_t offset, int32_t length, uint32_t access) {
    HostContext* hc = hgCurrent(x);
    HG_CHECK_ON_RETURN("glMapBufferRange")
    if (!hc) return 0;
    return mapRange(x, hc, target, intptr_t(uint32_t(offset)), intptr_t(uint32_t(length)), access);
}
void hg_glFlushMappedBufferRange(Ctx& x, uint32_t target, int32_t offset, int32_t length) {
    HostContext* hc = hgCurrent(x);
    HG_CHECK_ON_RETURN("glFlushMappedBufferRange")
    if (!hc) return;
    auto it = hc->mapped.find(hgBoundBuffer(hc, target));
    if (it == hc->mapped.end() || !it->second.host) return;
    MappedBuffer& m = it->second;
    if (offset < 0 || length <= 0 || int64_t(offset) + int64_t(length) > int64_t(m.length) || !hgStillMapped(hc, target)) return;
    std::memcpy(static_cast<uint8_t*>(m.host) + offset, x.mem.host(m.guest + uint32_t(offset)), size_t(length));
    if (hc->fn.glFlushMappedBufferRange) hc->fn.glFlushMappedBufferRange(target, offset, length);
}
bool hg_glUnmapBufferOES(Ctx& x, uint32_t target) {
    HostContext* hc = hgCurrent(x);
    HG_CHECK_ON_RETURN("glUnmapBufferOES")
    if (!hc) return false;
    auto it = hc->mapped.find(hgBoundBuffer(hc, target));
    if (it == hc->mapped.end()) return false;
    MappedBuffer m = it->second;
    hc->mapped.erase(it);
    bool ok = true;
    if (m.host && !hgStillMapped(hc, target)) {
        ok = false;   // glBufferData replaced the storage since: the mapping ended there
    } else if (m.host) {
        if ((m.access & kMapWriteBit) && !(m.access & kMapFlushExplicitBit))
            std::memcpy(m.host, x.mem.host(m.guest), size_t(m.length));
        if (x.proc.corruptor().enabled() && (m.access & kMapWriteBit)) x.proc.glitcher().fillsPart(hc, target, size_t(m.offset), size_t(m.length), x.mem.host(m.guest));
        if (hc->fn.glUnmapBuffer) ok = hc->fn.glUnmapBuffer(target) != 0;
        else if (hc->fn.glUnmapBufferOES) ok = hc->fn.glUnmapBufferOES(target) != 0;
    } else if (m.access & kMapWriteBit) {
        // No driver mapping (ES 1.1 without MapBufferRange): write the shadow back.
        if (hc->fn.glBufferSubData) hc->fn.glBufferSubData(target, m.offset, m.length, x.mem.host(m.guest));
    }
    x.proc.heap().free(m.guest);
    return ok;
}
uint32_t hg_glMapBuffer(Ctx& x, uint32_t target, uint32_t access) { return hg_glMapBufferOES(x, target, access); }
uint32_t hg_glMapBufferRangeEXT(Ctx& x, uint32_t target, int32_t offset, int32_t length, uint32_t access) {
    return hg_glMapBufferRange(x, target, offset, length, access);
}
void hg_glFlushMappedBufferRangeEXT(Ctx& x, uint32_t target, int32_t offset, int32_t length) {
    hg_glFlushMappedBufferRange(x, target, offset, length);
}
bool hg_glUnmapBuffer(Ctx& x, uint32_t target) { return hg_glUnmapBufferOES(x, target); }
void hg_glGetBufferPointervOES(Ctx& x, uint32_t target, uint32_t pname, GuestPtr out) {
    HostContext* hc = hgCurrent(x);
    if (!hc || !out) return;
    auto it = hc->mapped.find(hgBoundBuffer(hc, target));
    x.mem.write<uint32_t>(out, pname == kBufferMapPointer && it != hc->mapped.end() ? it->second.guest : 0);
}

// ------------------------------------------------------------- multisample ---

// Depth and stencil textures attached beside a scaled drawable (Minecraft: Story Mode attaches a
// depth-stencil texture to its screen framebuffer) are made again at the drawable's real size, with
// the formats the game gave; at the game's size they confined drawing to a corner of the picture.
void reconcileScaledTextures(Ctx& x, HostContext* hc) {
    if (resolutionFactor(x.proc) <= 1) return;
    State& st = S(x.proc);
    auto attachmentParam = hc->fn.glGetFramebufferAttachmentParameteriv
        ? hc->fn.glGetFramebufferAttachmentParameteriv : hc->fn.glGetFramebufferAttachmentParameterivOES;
    auto rbParam = hc->fn.glGetRenderbufferParameteriv ? hc->fn.glGetRenderbufferParameteriv : hc->fn.glGetRenderbufferParameterivOES;
    auto bindRb = hc->fn.glBindRenderbuffer ? hc->fn.glBindRenderbuffer : hc->fn.glBindRenderbufferOES;
    if (!attachmentParam || !rbParam || !bindRb || !hc->fn.glBindTexture || hgGetInt(hc, kFramebufferBinding) == 0) return;
    int32_t colorType = 0, colorName = 0, cw = 0, ch = 0;
    struct Remake { uint32_t name; State::TexInfo info; };
    std::vector<Remake> remake;
    int k = 1;
    {
        GuestErrorScope quiet(hc);
        attachmentParam(kFramebuffer, kColorAttachment0, kFbAttachmentObjectType, &colorType);
        if (uint32_t(colorType) != kRenderbuffer) return;
        attachmentParam(kFramebuffer, kColorAttachment0, kFbAttachmentObjectName, &colorName);
        k = scaledRb(hc, st, uint32_t(colorName));
        const int32_t savedRb = hgGetInt(hc, kRenderbufferBinding);
        bindRb(kRenderbuffer, uint32_t(colorName));
        rbParam(kRenderbuffer, kRenderbufferWidth, &cw);
        rbParam(kRenderbuffer, kRenderbufferHeight, &ch);
        bindRb(kRenderbuffer, uint32_t(savedRb));
        for (uint32_t point : {kDepthAttachment, kStencilAttachment}) {
            int32_t type = 0, name = 0;
            attachmentParam(kFramebuffer, point, kFbAttachmentObjectType, &type);
            if (type != 0x1702 /*TEXTURE*/) continue;
            attachmentParam(kFramebuffer, point, kFbAttachmentObjectName, &name);
            std::lock_guard<std::mutex> lk(st.mu);
            auto it = st.textures.find(key2(hc->guestSharegroup, uint32_t(name)));
            if (it == st.textures.end()) continue;
            const State::TexInfo& t = it->second;
            if (t.w != cw / k || t.h != ch / k || t.scale == k) continue;   // not the drawable's size, or already right
            if (std::none_of(remake.begin(), remake.end(), [&](const Remake& r) { return r.name == uint32_t(name); }))
                remake.push_back({uint32_t(name), t});
        }
    }
    if (remake.empty()) return;
    const int32_t savedTex = hgGetInt(hc, 0x8069);
    for (const Remake& r : remake) {
        hc->fn.glBindTexture(0x0DE1, r.name);
        remakingTexture = true;
        hg_glTexImage2D(x, 0x0DE1, 0, r.info.internalFormat, cw, ch, 0, r.info.format, r.info.type, 0);
        remakingTexture = false;
        std::lock_guard<std::mutex> lk(st.mu);
        st.textures[key2(hc->guestSharegroup, r.name)].scale = k;
        st.texturesGrew |= k > 1;
    }
    hc->fn.glBindTexture(0x0DE1, uint32_t(savedTex));
}

// A game may set its viewport before it connects the screen to its framebuffer, and never again (Angry Birds does, on every
// device): what is attached decides how large the viewport has to be, just as what is bound does.
void afterAttaching(Ctx& x, uint32_t texture) {
    HostContext* hc = hgCurrent(x);
    if (leavesOut(hc)) hc->leavesOutFbo = 0;   // what comes now may not be for the screen
    if (!hc || resolutionFactor(x.proc) <= 1) return;
    if (texture) noLongerBlank(x.proc, hc, texture);
    reconcileScaledAttachments(x.proc, hc);
    reapplyScaledViewport(x.proc, hc);
}
void hg_glFramebufferTexture2D(Ctx& x, uint32_t target, uint32_t attachment, uint32_t textarget, uint32_t texture, int32_t level) {
    hg_glFramebufferTexture2DGenerated(x, target, attachment, textarget, texture, level);
    if (HostContext* hc = hgCurrent(x)) reconcileScaledTextures(x, hc);
    afterAttaching(x, texture);
}
void hg_glFramebufferTexture2DOES(Ctx& x, uint32_t target, uint32_t attachment, uint32_t textarget, uint32_t texture, int32_t level) {
    hg_glFramebufferTexture2DOESGenerated(x, target, attachment, textarget, texture, level);
    if (HostContext* hc = hgCurrent(x)) reconcileScaledTextures(x, hc);
    afterAttaching(x, texture);
}

// A copy of the screen into a texture (a blur, a page that fades out). Of the larger picture a game would get the corner that
// has its own size. The texture is made as much larger as the picture is, where a driver takes that; else the copy is shrunk.
// Both have a factor of their own: the picture that is read, and the texture that it goes into.
bool copyScaled(Ctx& x, HostContext* hc, uint32_t target, int32_t level, int32_t xo, int32_t yo, int32_t fromX, int32_t fromY, int32_t w, int32_t h, uint32_t internalFormat) {
    if (resolutionFactor(x.proc) <= 1 || w <= 0 || h <= 0 || !hc->fn.glCopyTexSubImage2D || !hc->fn.glCopyTexImage2D) return false;
    const int k = currentFramebufferScale(x.proc, hc, true);
    State& st = S(x.proc);
    const uint32_t name = target == 0x0DE1 && level == 0 ? uint32_t(hgGetInt(hc, 0x8069)) : 0;
    const uint64_t key = key2(hc->guestSharegroup, name);
    State::TexInfo info = textureInfo(x.proc, hc, name);
    const auto isNow = [&](int scale) {   // for a new one
        if (!name) return;
        std::lock_guard<std::mutex> lk(st.mu);
        st.textures[key] = {w, h, int32_t(internalFormat), internalFormat, kUnsignedByte, scale, false};
        st.texturesGrew |= scale > 1;
    };
    if ((k <= 1 && (internalFormat || info.scale <= 1)) || beyondPictures(fromX, fromY, w, h)) {   // as the game asks
        if (internalFormat) isNow(1); else if (name) noLongerBlank(x.proc, hc, name);
        return false;
    }
    if (!internalFormat && info.scale > 1 && !fits(hc, info, xo, yo, w, h)) return true;
    // Old drivers only repeat or shrink a texture whose sides are powers of two: such a one has to stay one.
    const auto even = [](int32_t a, int32_t b) { return (a & (a - 1)) == 0 && (b & (b - 1)) == 0; };
    const auto grows = [&](int32_t a, int32_t b) { return a * k <= 4096 && b * k <= 4096 && (even(a * k, b * k) || !even(a, b)); };
    if (internalFormat && name && grows(w, h)) {
        hc->fn.glCopyTexImage2D(target, 0, internalFormat, fromX * k, fromY * k, w * k, h * k, 0);
        isNow(k);
        return true;
    }
    if (!internalFormat && k > 1 && info.scale == 1 && info.blank && grows(info.w, info.h)) {
        remakingTexture = true;
        hg_glTexImage2D(x, target, 0, info.internalFormat, info.w * k, info.h * k, 0, info.format, info.type, 0);
        remakingTexture = false;
        info.scale = k;
        info.blank = false;
        std::lock_guard<std::mutex> lk(st.mu);
        st.textures[key] = info;
        st.texturesGrew = true;
    }
    if (!internalFormat && info.scale == k) {
        hc->fn.glCopyTexSubImage2D(target, 0, xo * k, yo * k, fromX * k, fromY * k, w * k, h * k);
        return true;
    }
    const uint32_t format = internalFormat ? internalFormat : info.format ? info.format : kRgba;
    const int channels = format == kRgba ? 4 : format == 0x1907 ? 3 : format == 0x190A ? 2 : format == 0x1906 || format == 0x1909 ? 1 : 0;
    if (!channels || !hc->fn.glReadPixels || !hc->fn.glTexImage2D || !hc->fn.glTexSubImage2D || !hc->fn.glPixelStorei) return false;
    // A few rows of the game's at a time: with a factor of three, nine pixels are read for each that stays.
    const int d = internalFormat ? 1 : info.scale;
    const size_t bigRow = size_t(w) * size_t(k) * 4, outRow = size_t(w) * size_t(d) * size_t(channels);
    const int32_t rows = std::clamp<int32_t>(int32_t((8u << 20) / (bigRow * size_t(k))), 1, h);
    std::vector<uint8_t> big(bigRow * size_t(k) * size_t(rows)), out(outRow * size_t(d) * size_t(h));
    std::optional<TightPack> packed;
    std::optional<TightUnpack> tight;
    { GuestErrorScope quiet(hc); packed.emplace(hc); tight.emplace(hc); }   // only these: if the copy fails, the game is to hear of it
    // Which of red, green, blue and opacity a texture of this format keeps.
    const int from[4] = {format == 0x1906 ? 3 : 0, format == 0x190A ? 3 : 1, 2, 3};
    for (int32_t yy = 0; yy < h; ++yy) {
        if (yy % rows == 0) hc->fn.glReadPixels(fromX * k, (fromY + yy) * k, w * k, std::min(rows, h - yy) * k, kRgba, kUnsignedByte, big.data());
        uint8_t* const first = out.data() + size_t(yy) * size_t(d) * outRow;
        for (int32_t xx = 0; xx < w; ++xx)
            for (int c = 0; c < channels; ++c) {
                uint32_t sum = 0;
                for (int dy = 0; dy < k; ++dy)
                    for (int dx = 0; dx < k; ++dx) sum += big[size_t(yy % rows * k + dy) * bigRow + size_t(xx * k + dx) * 4 + size_t(from[c])];
                for (int i = 0; i < d; ++i) first[(size_t(xx) * size_t(d) + size_t(i)) * size_t(channels) + size_t(c)] = uint8_t(sum / uint32_t(k * k));
            }
        for (int i = 1; i < d; ++i) std::memcpy(first + size_t(i) * outRow, first, outRow);
    }
    if (internalFormat) hc->fn.glTexImage2D(target, level, int32_t(internalFormat), w, h, 0, format, kUnsignedByte, out.data());
    else hc->fn.glTexSubImage2D(target, level, xo * d, yo * d, w * d, h * d, format, kUnsignedByte, out.data());
    if (internalFormat) isNow(1);
    return true;
}
void hg_glCopyTexImage2D(Ctx& x, uint32_t target, int32_t level, uint32_t internalFormat, int32_t fromX, int32_t fromY, int32_t w, int32_t h, int32_t border) {
    HostContext* hc = hgCurrent(x);
    readsPicture(hc);
    if (hc && !border && copyScaled(x, hc, target, level, 0, 0, fromX, fromY, w, h, internalFormat)) return;
    hg_glCopyTexImage2DGenerated(x, target, level, internalFormat, fromX, fromY, w, h, border);
}
void hg_glCopyTexSubImage2D(Ctx& x, uint32_t target, int32_t level, int32_t xo, int32_t yo, int32_t fromX, int32_t fromY, int32_t w, int32_t h) {
    HostContext* hc = hgCurrent(x);
    readsPicture(hc);
    if (hc && copyScaled(x, hc, target, level, xo, yo, fromX, fromY, w, h, 0)) return;
    hg_glCopyTexSubImage2DGenerated(x, target, level, xo, yo, fromX, fromY, w, h);
}

void afterDrawableStorage(Ctx& x) {
    if (HostContext* hc = hgCurrent(x)) reconcileScaledTextures(x, hc);
}

// ------------------------------------------------------------- attachments ---
// Apple's drivers accept a detach written as (target, attachment, 0, 0); the ES
// spec wants GL_RENDERBUFFER as the third argument even then, and other drivers
// reject it, leaving the old attachment in place.
void hg_glFramebufferRenderbuffer(Ctx& x, uint32_t target, uint32_t attachment, uint32_t rbtarget, uint32_t renderbuffer) {
    HG_BEGIN(glFramebufferRenderbuffer)
    if (rbtarget == 0 && renderbuffer == 0) rbtarget = kRenderbuffer;
    hc->fn.glFramebufferRenderbuffer(target, attachment, rbtarget, renderbuffer);
    if (hgDebug || hc->trace) hgAfter(x, hc, "glFramebufferRenderbuffer", [&] { return hgArgs(target, attachment, rbtarget, renderbuffer); });
    afterAttaching(x, 0);
}
void hg_glFramebufferRenderbufferOES(Ctx& x, uint32_t target, uint32_t attachment, uint32_t rbtarget, uint32_t renderbuffer) {
    HG_BEGIN(glFramebufferRenderbufferOES)
    if (rbtarget == 0 && renderbuffer == 0) rbtarget = kRenderbuffer;
    hc->fn.glFramebufferRenderbufferOES(target, attachment, rbtarget, renderbuffer);
    if (hgDebug || hc->trace) hgAfter(x, hc, "glFramebufferRenderbufferOES", [&] { return hgArgs(target, attachment, rbtarget, renderbuffer); });
    afterAttaching(x, 0);
}

void hg_glResolveMultisampleFramebufferAPPLE(Ctx& x) {
    HostContext* hc = hgCurrent(x);
    HG_CHECK_ON_RETURN("glResolveMultisampleFramebufferAPPLE")
    if (!hc) return;
    if (hc->fn.glResolveMultisampleFramebufferAPPLE) { hc->fn.glResolveMultisampleFramebufferAPPLE(); return; }
    if (!hc->fn.glBlitFramebuffer) { hgMissing(x, hc, "glResolveMultisampleFramebufferAPPLE"); return; }
    // READ = multisampled source, DRAW = resolve target (APPLE uses the same enum values).
    const uint32_t readFb = uint32_t(hgGetInt(hc, kReadFramebufferBinding));
    int32_t w = 0, h = 0, type = 0, name = 0;
    if (readFb) {
        hc->fn.glGetFramebufferAttachmentParameteriv(kReadFramebuffer, kColorAttachment0, kFbAttachmentObjectType, &type);
        hc->fn.glGetFramebufferAttachmentParameteriv(kReadFramebuffer, kColorAttachment0, kFbAttachmentObjectName, &name);
        if (uint32_t(type) == kRenderbuffer && name) {
            const int32_t prev = hgGetInt(hc, kRenderbufferBinding);
            hc->fn.glBindRenderbuffer(kRenderbuffer, uint32_t(name));
            hc->fn.glGetRenderbufferParameteriv(kRenderbuffer, kRenderbufferWidth, &w);
            hc->fn.glGetRenderbufferParameteriv(kRenderbuffer, kRenderbufferHeight, &h);
            hc->fn.glBindRenderbuffer(kRenderbuffer, uint32_t(prev));
        }
    }
    if (w <= 0 || h <= 0) return;
    hc->fn.glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, kColorBufferBit, kNearest);
}

// A picture with several samples for each pixel can only be copied to the same place at the same size (OpenGL ES 3.0, 4.3.3).
// When the two sides have different factors, the part first goes into a plain picture as large as the whole one, and from
// there to where the game wants it. False: it has one sample, or is a texture, and the driver can do it at once.
bool blitsInTwoSteps(HostContext* hc, const std::array<int32_t, 4>& from, const std::array<int32_t, 4>& to, uint32_t filter) {
    const auto& f = hc->fn;
    if (!f.glGetFramebufferAttachmentParameteriv || !f.glGetRenderbufferParameteriv || !f.glBindRenderbuffer || !f.glBindFramebuffer || !f.glRenderbufferStorage ||
        !f.glFramebufferRenderbuffer || !f.glGenFramebuffers || !f.glGenRenderbuffers || !f.glDeleteFramebuffers || !f.glDeleteRenderbuffers || !f.glBlitFramebuffer) return false;
    GuestErrorScope quiet(hc);
    const uint32_t read = uint32_t(hgGetInt(hc, kReadFramebufferBinding)), draw = uint32_t(hgGetInt(hc, kDrawFramebufferBinding)), bound = uint32_t(hgGetInt(hc, kRenderbufferBinding));
    int32_t type = 0, name = 0, samples = 0, format = 0, w = 0, h = 0;
    if (read) f.glGetFramebufferAttachmentParameteriv(kReadFramebuffer, kColorAttachment0, kFbAttachmentObjectType, &type);
    if (uint32_t(type) != kRenderbuffer) return false;
    f.glGetFramebufferAttachmentParameteriv(kReadFramebuffer, kColorAttachment0, kFbAttachmentObjectName, &name);
    f.glBindRenderbuffer(kRenderbuffer, uint32_t(name));
    f.glGetRenderbufferParameteriv(kRenderbuffer, 0x8CAB /*RENDERBUFFER_SAMPLES*/, &samples);
    f.glGetRenderbufferParameteriv(kRenderbuffer, kRenderbufferInternalFormat, &format);
    f.glGetRenderbufferParameteriv(kRenderbuffer, kRenderbufferWidth, &w);
    f.glGetRenderbufferParameteriv(kRenderbuffer, kRenderbufferHeight, &h);
    const bool needed = samples > 0 && w > 0 && h > 0;
    if (needed) {
        uint32_t plain = 0, between = 0;
        f.glGenRenderbuffers(1, &plain);
        f.glBindRenderbuffer(kRenderbuffer, plain);
        f.glRenderbufferStorage(kRenderbuffer, uint32_t(format), w, h);
        f.glGenFramebuffers(1, &between);
        f.glBindFramebuffer(kDrawFramebuffer, between);
        f.glFramebufferRenderbuffer(kDrawFramebuffer, kColorAttachment0, kRenderbuffer, plain);
        // The game's scissor box is about where its own copy goes, not about this one.
        const bool cuts = f.glIsEnabled && f.glDisable && f.glEnable && f.glIsEnabled(0x0C11 /*SCISSOR_TEST*/);
        const int32_t left = std::min(from[0], from[2]), low = std::min(from[1], from[3]), right = std::max(from[0], from[2]), high = std::max(from[1], from[3]);
        if (cuts) f.glDisable(0x0C11);
        f.glBlitFramebuffer(left, low, right, high, left, low, right, high, kColorBufferBit, kNearest);
        if (cuts) f.glEnable(0x0C11);
        f.glBindFramebuffer(kReadFramebuffer, between);
        f.glBindFramebuffer(kDrawFramebuffer, draw);
        // This is the game's own copy: what goes wrong with it is for the game to know, and nothing from before it is.
        const auto error = [&] { return f.glGetError ? f.glGetError() : 0u; };
        for (int i = 0; i < 16 && error(); ++i) {}
        f.glBlitFramebuffer(from[0], from[1], from[2], from[3], to[0], to[1], to[2], to[3], kColorBufferBit, filter);
        const uint32_t its = error();
        if (its && !hc->guestError) hc->guestError = its;
        f.glBindFramebuffer(kReadFramebuffer, read);
        f.glDeleteFramebuffers(1, &between);
        f.glDeleteRenderbuffers(1, &plain);
    }
    f.glBindRenderbuffer(kRenderbuffer, bound);
    return needed;
}

// A copy from one framebuffer to another. Both sides have a factor of their own, as in copyScaled().
void hg_glBlitFramebuffer(Ctx& x, int32_t fromX0, int32_t fromY0, int32_t fromX1, int32_t fromY1, int32_t toX0, int32_t toY0, int32_t toX1, int32_t toY1,
                          uint32_t mask, uint32_t filter) {
    HostContext* hc = hgCurrent(x);
    if (hc && (mask & kColorBufferBit)) readsPicture(hc);
    const bool larger = hc && resolutionFactor(x.proc) > 1;
    const int from = larger ? currentFramebufferScale(x.proc, hc, true) : 1, to = larger ? currentFramebufferScale(x.proc, hc) : 1;
    if (from != to && (mask & kColorBufferBit) &&
        blitsInTwoSteps(hc, {fromX0 * from, fromY0 * from, fromX1 * from, fromY1 * from}, {toX0 * to, toY0 * to, toX1 * to, toY1 * to}, filter)) {
        mask &= ~kColorBufferBit;
        if (!mask) return;
    }
    hg_glBlitFramebufferGenerated(x, fromX0 * from, fromY0 * from, fromX1 * from, fromY1 * from, toX0 * to, toY0 * to, toX1 * to, toY1 * to, mask, filter);
}

// ------------------------------------------------------------------- syncs ---

uint32_t hg_glFenceSyncAPPLE(Ctx& x, uint32_t condition, uint32_t flags) {
    HostContext* hc = hgCurrent(x);
    if (!hc || !hc->fn.glFenceSync) { hgMissing(x, hc, "glFenceSyncAPPLE"); return 0; }
    void* s = hc->fn.glFenceSync(condition, flags);
    if (!s) return 0;
    State& st = S(x.proc);
    std::lock_guard<std::mutex> lk(st.mu);
    const uint32_t h = st.nextSync++;
    st.syncs[h] = s;
    return h;
}
static void* syncOf(Ctx& x, uint32_t h) {
    State& st = S(x.proc);
    std::lock_guard<std::mutex> lk(st.mu);
    auto it = st.syncs.find(h);
    return it == st.syncs.end() ? nullptr : it->second;
}
bool hg_glIsSyncAPPLE(Ctx& x, uint32_t h) { return syncOf(x, h) != nullptr; }
void hg_glDeleteSyncAPPLE(Ctx& x, uint32_t h) {
    HostContext* hc = hgCurrent(x);
    void* s = syncOf(x, h);
    if (!s) return;
    if (hc && hc->fn.glDeleteSync) hc->fn.glDeleteSync(s);
    State& st = S(x.proc);
    std::lock_guard<std::mutex> lk(st.mu);
    st.syncs.erase(h);
}
uint32_t hg_glClientWaitSyncAPPLE(Ctx& x, uint32_t h, uint32_t flags, uint64_t timeout) {
    HostContext* hc = hgCurrent(x);
    void* s = syncOf(x, h);
    if (!hc || !s || !hc->fn.glClientWaitSync) return 0x911A;   // GL_ALREADY_SIGNALED
    return hc->fn.glClientWaitSync(s, flags, timeout);
}
void hg_glWaitSyncAPPLE(Ctx& x, uint32_t h, uint32_t flags, uint64_t timeout) {
    HostContext* hc = hgCurrent(x);
    void* s = syncOf(x, h);
    if (hc && s && hc->fn.glWaitSync) hc->fn.glWaitSync(s, flags, timeout);
}
void hg_glGetSyncivAPPLE(Ctx& x, uint32_t h, uint32_t pname, int32_t bufSize, GuestPtr length, GuestPtr values) {
    HostContext* hc = hgCurrent(x);
    void* s = syncOf(x, h);
    if (!hc || !s || !hc->fn.glGetSynciv) return;
    hc->fn.glGetSynciv(s, pname, bufSize, static_cast<int32_t*>(HG_PTR(x, length)), static_cast<int32_t*>(HG_PTR(x, values)));
}

// Debug labels and markers: nothing to forward.
void hg_glLabelObjectEXT(Ctx&, uint32_t, uint32_t, int32_t, GuestPtr) {}
void hg_glPushGroupMarkerEXT(Ctx&, int32_t, GuestPtr) {}
void hg_glPopGroupMarkerEXT(Ctx&) {}
void hg_glInsertEventMarkerEXT(Ctx&, int32_t, GuestPtr) {}

// ------------------------------------------------------- ES 1.1 fixed point ---
// GLfixed is 16.16. Enum-valued parameters (texture env mode, fog mode, texture
// parameters) are passed as the enum itself, not scaled.

namespace {
inline float fx(int32_t v) { return float(v) / 65536.0f; }
int fixedCount(uint32_t pname) {
    switch (pname) {
        case 0x1200: case 0x1201: case 0x1202: case 0x1600: case 0x0B53: case 0x0B66: case 0x2201:
            return 4;   // AMBIENT, DIFFUSE, SPECULAR, EMISSION, LIGHT_MODEL_AMBIENT, FOG_COLOR, TEXTURE_ENV_COLOR
        case 0x1203: return 4;   // POSITION
        case 0x1204: return 3;   // SPOT_DIRECTION
        case 0x1602: return 4;   // AMBIENT_AND_DIFFUSE
        default: return 1;
    }
}
bool enumParam(uint32_t pname) {
    switch (pname) {
        case 0x2200:             // TEXTURE_ENV_MODE
        case 0x8571: case 0x8572: // COMBINE_RGB, COMBINE_ALPHA
        case 0x8580: case 0x8581: case 0x8582: case 0x8588: case 0x8589: case 0x858A:   // SRCn_RGB / SRCn_ALPHA
        case 0x8590: case 0x8591: case 0x8592: case 0x8598: case 0x8599: case 0x859A:   // OPERANDn
        case 0x0B65:             // FOG_MODE
        case 0x8862:             // COORD_REPLACE_OES
        case 0x2800: case 0x2801: case 0x2802: case 0x2803: case 0x8191:   // texture filters/wrap, GENERATE_MIPMAP
            return true;
        default:
            return false;
    }
}
} // namespace

#define FX_CALL(name, ...) do { HostContext* hc = hgCurrent(x); if (!hc || !hc->fn.name) { hgMissing(x, hc, #name); return; } hc->fn.name(__VA_ARGS__); } while (0)

void hgx_alphaFuncx(Ctx& x, uint32_t f, int32_t r) { FX_CALL(glAlphaFunc, f, fx(r)); }
void hgx_clearColorx(Ctx& x, int32_t r, int32_t g, int32_t b, int32_t a) { FX_CALL(glClearColor, fx(r), fx(g), fx(b), fx(a)); }
void hgx_clearDepthx(Ctx& x, int32_t d) { FX_CALL(glClearDepthf, fx(d)); }
void hgx_color4x(Ctx& x, int32_t r, int32_t g, int32_t b, int32_t a) { FX_CALL(glColor4f, fx(r), fx(g), fx(b), fx(a)); }
void hgx_depthRangex(Ctx& x, int32_t n, int32_t f) { FX_CALL(glDepthRangef, fx(n), fx(f)); }
void hgx_lineWidthx(Ctx& x, int32_t w) { FX_CALL(glLineWidth, fx(w)); }
void hgx_pointSizex(Ctx& x, int32_t s) { FX_CALL(glPointSize, fx(s)); }
void hgx_polygonOffsetx(Ctx& x, int32_t f, int32_t u) { FX_CALL(glPolygonOffset, fx(f), fx(u)); }
void hgx_sampleCoveragex(Ctx& x, int32_t v, uint32_t inv) { FX_CALL(glSampleCoverage, fx(v), uint8_t(inv & 0xFF)); }
void hgx_normal3x(Ctx& x, int32_t a, int32_t b, int32_t c) { FX_CALL(glNormal3f, fx(a), fx(b), fx(c)); }
void hgx_multiTexCoord4x(Ctx& x, uint32_t t, int32_t s, int32_t tt, int32_t r, int32_t q) { FX_CALL(glMultiTexCoord4f, t, fx(s), fx(tt), fx(r), fx(q)); }
void hgx_rotatex(Ctx& x, int32_t a, int32_t b, int32_t c, int32_t d) { FX_CALL(glRotatef, fx(a), fx(b), fx(c), fx(d)); }
void hgx_scalex(Ctx& x, int32_t a, int32_t b, int32_t c) { FX_CALL(glScalef, fx(a), fx(b), fx(c)); }
void hgx_translatex(Ctx& x, int32_t a, int32_t b, int32_t c) { FX_CALL(glTranslatef, fx(a), fx(b), fx(c)); }
void hgx_orthox(Ctx& x, int32_t l, int32_t r, int32_t b, int32_t t, int32_t n, int32_t f) { hg_glOrthof(x, fx(l), fx(r), fx(b), fx(t), fx(n), fx(f)); }
void hgx_frustumx(Ctx& x, int32_t l, int32_t r, int32_t b, int32_t t, int32_t n, int32_t f) { hg_glFrustumf(x, fx(l), fx(r), fx(b), fx(t), fx(n), fx(f)); }
void hgx_loadMatrixx(Ctx& x, GuestPtr m) {
    float f[16];
    for (int i = 0; i < 16; ++i) f[i] = fx(x.mem.read<int32_t>(m + uint32_t(i) * 4));
    FX_CALL(glLoadMatrixf, f);
}
void hgx_multMatrixx(Ctx& x, GuestPtr m) {
    float f[16];
    for (int i = 0; i < 16; ++i) f[i] = fx(x.mem.read<int32_t>(m + uint32_t(i) * 4));
    FX_CALL(glMultMatrixf, f);
}
void hgx_clipPlanex(Ctx& x, uint32_t plane, GuestPtr eq) {
    HostContext* hc = hgCurrent(x);
    if (!hc || !eq) return;
    double d[4];
    float f[4];
    for (int i = 0; i < 4; ++i) { f[i] = fx(x.mem.read<int32_t>(eq + uint32_t(i) * 4)); d[i] = f[i]; }
    if (hc->fn.glClipPlanef) hc->fn.glClipPlanef(plane, f);
    else if (hc->fn.glClipPlane) hc->fn.glClipPlane(plane, d);
}
void hgx_fogx(Ctx& x, uint32_t pname, int32_t p) {
    if (enumParam(pname)) FX_CALL(glFogf, pname, float(p));
    else FX_CALL(glFogf, pname, fx(p));
}
void hgx_fogxv(Ctx& x, uint32_t pname, GuestPtr v) {
    float f[4] = {};
    const int n = fixedCount(pname);
    for (int i = 0; i < n; ++i) { const int32_t r = x.mem.read<int32_t>(v + uint32_t(i) * 4); f[i] = enumParam(pname) ? float(r) : fx(r); }
    FX_CALL(glFogfv, pname, f);
}
void hgx_lightModelx(Ctx& x, uint32_t pname, int32_t p) { FX_CALL(glLightModelf, pname, fx(p)); }
void hgx_lightModelxv(Ctx& x, uint32_t pname, GuestPtr v) {
    float f[4] = {};
    for (int i = 0; i < fixedCount(pname); ++i) f[i] = fx(x.mem.read<int32_t>(v + uint32_t(i) * 4));
    FX_CALL(glLightModelfv, pname, f);
}
void hgx_lightx(Ctx& x, uint32_t light, uint32_t pname, int32_t p) { FX_CALL(glLightf, light, pname, fx(p)); }
void hgx_lightxv(Ctx& x, uint32_t light, uint32_t pname, GuestPtr v) {
    float f[4] = {};
    for (int i = 0; i < fixedCount(pname); ++i) f[i] = fx(x.mem.read<int32_t>(v + uint32_t(i) * 4));
    FX_CALL(glLightfv, light, pname, f);
}
void hgx_materialx(Ctx& x, uint32_t face, uint32_t pname, int32_t p) { FX_CALL(glMaterialf, face, pname, fx(p)); }
void hgx_materialxv(Ctx& x, uint32_t face, uint32_t pname, GuestPtr v) {
    float f[4] = {};
    for (int i = 0; i < fixedCount(pname); ++i) f[i] = fx(x.mem.read<int32_t>(v + uint32_t(i) * 4));
    FX_CALL(glMaterialfv, face, pname, f);
}
void hgx_pointParameterx(Ctx& x, uint32_t pname, int32_t p) { FX_CALL(glPointParameterf, pname, fx(p)); }
void hgx_pointParameterxv(Ctx& x, uint32_t pname, GuestPtr v) {
    float f[3] = {};
    const int n = pname == 0x8129 ? 3 : 1;   // POINT_DISTANCE_ATTENUATION
    for (int i = 0; i < n; ++i) f[i] = fx(x.mem.read<int32_t>(v + uint32_t(i) * 4));
    FX_CALL(glPointParameterfv, pname, f);
}
void hgx_texEnvx(Ctx& x, uint32_t target, uint32_t pname, int32_t p) {
    if (enumParam(pname) || pname == 0x8573 || pname == 0x0D1C)   // RGB_SCALE / ALPHA_SCALE are small integers in practice
        FX_CALL(glTexEnvi, target, pname, p >= 65536 ? p / 65536 : p);
    else FX_CALL(glTexEnvf, target, pname, fx(p));
}
void hgx_texEnvxv(Ctx& x, uint32_t target, uint32_t pname, GuestPtr v) {
    if (pname == 0x2201) {   // TEXTURE_ENV_COLOR
        float f[4];
        for (int i = 0; i < 4; ++i) f[i] = fx(x.mem.read<int32_t>(v + uint32_t(i) * 4));
        FX_CALL(glTexEnvfv, target, pname, f);
    } else {
        hgx_texEnvx(x, target, pname, x.mem.read<int32_t>(v));
    }
}
void hgx_texParameterx(Ctx& x, uint32_t target, uint32_t pname, int32_t p) { FX_CALL(glTexParameteri, target, pname, p); }
void hgx_texParameterxv(Ctx& x, uint32_t target, uint32_t pname, GuestPtr v) { FX_CALL(glTexParameteri, target, pname, x.mem.read<int32_t>(v)); }
void hgx_getFixedv(Ctx& x, uint32_t pname, GuestPtr out) {
    HostContext* hc = hgCurrent(x);
    if (!hc || !hc->fn.glGetFloatv || !out) return;
    float f[16] = {};
    hc->fn.glGetFloatv(pname, f);
    // Matrices return 16 values; everything the apps ask for fits.
    const int n = (pname == 0x0BA6 || pname == 0x0BA7 || pname == 0x0BA8) ? 16 : fixedCount(pname);
    for (int i = 0; i < n; ++i) x.mem.write<int32_t>(out + uint32_t(i) * 4, int32_t(std::lround(f[i] * 65536.0f)));
}

// --------------------------------------------------------------- lifecycle ---

bool enabled(Process& p) { return p.config().hostGL != nullptr; }

static State& ready(Process& p) {
    State& st = S(p);
    if (!st.platform) st.platform = p.config().hostGL;
    return st;
}

void* contextCreate(Process& p, uint32_t guestContext, int api, uint32_t guestSharegroup) {
    State& st = ready(p);
    // Testing aid: HVM_GPU_DISABLE_API=1 (or 2) acts as if the driver lacked that API.
    if (const char* off = std::getenv("HVM_GPU_DISABLE_API"); off && std::atoi(off) == api) return nullptr;
    auto hc = makeContext(p, api, guestContext, guestSharegroup, false);
    if (!hc) return nullptr;
    void* h = hc->handle;
    std::lock_guard<std::mutex> lk(st.mu);
    st.contexts[guestContext] = std::move(hc);
    return h;
}

void contextDestroy(Process& p, uint32_t guestContext) {
    discardExpiredBinding();
    State& st = ready(p);
    std::unique_ptr<HostContext> hc;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = st.contexts.find(guestContext);
        if (it == st.contexts.end()) return;
        hc = std::move(it->second);
        st.contexts.erase(it);
        for (auto r = st.shareRoot.begin(); r != st.shareRoot.end();) {
            if (r->second == hc.get()) r = st.shareRoot.erase(r);
            else ++r;
        }
        if (st.lastGuestContext == guestContext) st.lastGuestContext = 0;
    }
    if (tls.proc == &p && tls.ctx == hc.get()) bind(p, nullptr);
    if (hc && hc->handle) st.platform->destroyContext(hc->handle);
}

void contextMakeCurrent(Process& p, uint32_t guestContext) {
    discardExpiredBinding();
    State& st = ready(p);
    HostContext* hc = nullptr;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = st.contexts.find(guestContext);
        if (it != st.contexts.end()) hc = it->second.get();
        if (hc) st.lastGuestContext = guestContext;
    }
    if (hgDebugLevel >= 2)
        p.log(LogLevel::Debug, "GL setCurrentContext guest " + std::to_string(guestContext) + " on thread " +
                                   std::to_string(p.currentThread().id) + (hc ? "" : " (no host context)"));
    if (tls.proc == &p && hc && tls.ctx &&
        (tls.ctx == hc || (tls.ctx->implicitWorker && tls.ctx->guestContext == guestContext)))
        return;   // already current here (or this thread's shared stand-in for it)
    bind(p, hc);
    // A guest context without a host context (its API isn't available on this
    // driver) renders in software; GL calls on this thread go to that path.
    if (!hc && guestContext) tls.software = true;
}

bool isHostContext(Process& p, uint32_t guestContext) {
    if (!enabled(p)) return false;
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    return st.contexts.count(guestContext) != 0;
}

// Which implementation serves a GL call on this thread.
static bool hgUseHost(Ctx& x) {
    discardExpiredBinding();
    if (tls.proc == &x.proc) {
        if (tls.ctx) return true;
        if (tls.software) return false;
    }
    State& st = S(x.proc);
    std::lock_guard<std::mutex> lk(st.mu);
    return st.lastGuestContext != 0 && st.contexts.count(st.lastGuestContext) != 0;
}

static HostContext* contextFor(Process& p, uint32_t guestContext) {
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    auto it = st.contexts.find(guestContext);
    return it == st.contexts.end() ? nullptr : it->second.get();
}

bool renderbufferStorageFromDrawable(Process& p, uint32_t guestContext, uint32_t layer, int width, int height, bool keeps) {
    discardExpiredBinding();
    State& st = ready(p);
    HostContext* hc = contextFor(p, guestContext);
    if (!hc) return false;
    if (tls.ctx != hc) bind(p, hc);
    const uint32_t rb = uint32_t(hgGetInt(hc, kRenderbufferBinding));
    if (!rb) return false;
    // Higher resolution: store the drawable larger (within 4096 pixels a side).
    int k = layer ? resolutionFactor(p) : 1;
    if (const uint32_t display = p.config().displayShortSidePixels; k > 1 && display && width > 0 && height > 0)
        k = std::min(k, enoughFor(std::min(width, height), int(display)));
    while (k > 1 && (width * k > 4096 || height * k > 4096)) --k;
    const int guestW = width, guestH = height;
    width *= k; height *= k;
    bool handled = false;
    bool ok = st.platform->drawableStorage(hc->handle, layer, width, height, handled);
    if (!handled) {
        auto storage = hc->fn.glRenderbufferStorage ? hc->fn.glRenderbufferStorage : hc->fn.glRenderbufferStorageOES;
        if (!storage || !layer) return layer == 0;
        storage(kRenderbuffer, kRgba8, width, height);
        ok = true;
    }
    if (k > 1)
        p.log(LogLevel::Info, "GPU: higher resolution: drawable " + std::to_string(guestW) + "x" + std::to_string(guestH) +
                                  " stored at " + std::to_string(k) + "x");
    p.log(LogLevel::Info, "GPU: drawable " + std::to_string(width) + "x" + std::to_string(height) + " for renderbuffer " +
                              std::to_string(rb) + (handled ? " (platform layer)" : " (RGBA8 storage)") + (ok ? "" : " FAILED"));
    Placement again;
    bool resend = false;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        const uint64_t key = key2(hc->guestSharegroup, rb);
        int oldW = 0, oldH = 0;
        // The layer's earlier drawable (this renderbuffer, or one the app deleted and made again).
        for (auto it = st.drawables.begin(); it != st.drawables.end();) {
            if (layer && it->second.layer == layer) {
                oldW = it->second.width; oldH = it->second.height;
                if (it->first != key) { it = st.drawables.erase(it); continue; }
            }
            ++it;
        }
        Drawable& d = st.drawables[key];
        d.layer = layer;
        d.keeps = keeps;
        if (ok || oldW <= 0) {   // a refused request leaves the drawable the size it still has
            if (d.width != width || d.height != height) { d.used[0] = d.used[1] = 0; d.used[2] = d.used[3] = -1; }
            d.width = width;
            d.height = height;
            d.scale = k;
            if (k > 1) st.scaledRbs[key] = k; else st.scaledRbs.erase(key);
        }
        // The platform may now show this layer through a new host layer, which has never been
        // told where the drawable sits (and the compositor only reports a placement that
        // changed). Say it again, scaled to the new drawable. Without this a game that makes
        // its drawable again after launch (Minecraft PE, when its keyboard view is added) was
        // shown unrotated, squeezed into a portrait picture, for the rest of the run.
        auto pl = st.placed.find(layer);
        if (ok && layer && pl != st.placed.end() && oldW > 0 && oldH > 0 && width > 0 && height > 0) {
            const float fx = float(oldW) / float(width), fy = float(oldH) / float(height);
            pl->second.unit[0] *= fx; pl->second.unit[1] *= fx;
            pl->second.unit[2] *= fy; pl->second.unit[3] *= fy;
            again = pl->second;
            resend = true;
        }
    }
    if (resend) st.platform->layerGeometry(layer, again.unit);
    if (resolutionFactor(p) > 1) reconcileScaledAttachments(p, hc);   // depth beside a drawable made again
    reapplyScaledViewport(p, hc);   // a viewport the game set before its drawable was enlarged
    return ok;
}

namespace {
// Every entry point the readback paths of presentRenderbuffer call.
// The runtime's own framebuffer calls. A native ES 1.1 context has only the OES
// spellings (calling the ES 2 entry points there does not bind anything on
// Apple's driver); emulated ES 1.1 (gles1) and ES 2/3 contexts use the core ones.
struct FbFns {
    void (*gen)(int32_t, uint32_t*) = nullptr;
    void (*bind)(uint32_t, uint32_t) = nullptr;
    void (*attach)(uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
};
FbFns fbFns(const HostContext* hc) {
    FbFns f;
    if (hc->api == 1 && !hc->gles1 && !hc->desktop && hc->fn.glGenFramebuffersOES && hc->fn.glBindFramebufferOES &&
        hc->fn.glFramebufferRenderbufferOES) {
        f.gen = reinterpret_cast<decltype(f.gen)>(hc->fn.glGenFramebuffersOES);
        f.bind = reinterpret_cast<decltype(f.bind)>(hc->fn.glBindFramebufferOES);
        f.attach = reinterpret_cast<decltype(f.attach)>(hc->fn.glFramebufferRenderbufferOES);
        return f;
    }
    f.gen = reinterpret_cast<decltype(f.gen)>(hc->fn.glGenFramebuffers);
    f.bind = reinterpret_cast<decltype(f.bind)>(hc->fn.glBindFramebuffer);
    f.attach = reinterpret_cast<decltype(f.attach)>(hc->fn.glFramebufferRenderbuffer);
    return f;
}
bool hasReadbackFns(const HostContext* hc) {
    const FbFns f = fbFns(hc);
    return hc->fn.glReadPixels && f.gen && f.bind && f.attach;
}
// The guest's draw and read framebuffer bindings; presentRenderbuffer borrows both while it reads back.
struct FbBindings { uint32_t draw = 0, read = 0; bool separate = false; };
FbBindings saveFbBindings(HostContext* hc) {
    FbBindings b;
    b.draw = uint32_t(hgGetInt(hc, kFramebufferBinding));
    b.read = b.draw;
    // A native ES 3 / desktop context has separate read and draw bindings even for an ES 2 guest
    // (APPLE_framebuffer_multisample); glBlitFramebuffer marks that capability. ES 1/2 contexts have one.
    // If EGL fell back to an ES 2 context the query is an unsupported enum and leaves the sentinel untouched:
    // then there is only the one binding, and restoring through the read/draw targets would be an error.
    if ((hc->api >= 3 || hc->desktop || hc->fn.glBlitFramebuffer || hc->fn.glResolveMultisampleFramebufferAPPLE) &&
        hc->fn.glGetIntegerv) {
        int32_t v[4] = {-1, -1, -1, -1};
        hc->fn.glGetIntegerv(kReadFramebufferBinding, v);
        if (v[0] != -1) b.read = uint32_t(v[0]);
    }
    b.separate = b.read != b.draw;
    return b;
}
void restoreFbBindings(HostContext* hc, const FbBindings& b) {
    const FbFns f = fbFns(hc);
    if (b.separate) {
        f.bind(kDrawFramebuffer, b.draw);
        f.bind(kReadFramebuffer, b.read);
    } else {
        f.bind(kFramebuffer, b.draw);
    }
}
// The drawable in `renderbuffer`, as it is now.
void readDrawable(HostContext* hc, uint32_t renderbuffer, int width, int height, std::vector<uint8_t>& rgba) {
    GuestErrorScope quiet(hc);
    const FbBindings saved = saveFbBindings(hc);
    const FbFns fb = fbFns(hc);
    if (!hc->readFbo) fb.gen(1, &hc->readFbo);
    fb.bind(kFramebuffer, hc->readFbo);
    fb.attach(kFramebuffer, kColorAttachment0, kRenderbuffer, renderbuffer);
    if (hc->fn.glFlush) hc->fn.glFlush();
    rgba.resize(size_t(width) * size_t(height) * 4);
    {
        const TightPack tight(hc);
        hc->fn.glReadPixels(0, 0, width, height, kRgba, kUnsignedByte, rgba.data());
    }
    restoreFbBindings(hc, saved);
}
} // namespace

void keepNextFrame(Process& p) {
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    st.kept = {};   // one that nobody came for shows how the game looked long ago
    st.keepFrame = true;
}

bool takeKeptFrame(Process& p, Pixels& frame, float unit[6]) {
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.kept.empty()) return false;
    frame = std::exchange(st.kept, {});
    std::copy(std::begin(st.keptUnit), std::end(st.keptUnit), unit);
    return true;
}

bool presentRenderbuffer(Process& p, uint32_t guestContext, uint32_t& layer, int& width, int& height,
                         std::vector<uint8_t>& rgba, bool& direct) {
    discardExpiredBinding();
    State& st = ready(p);
    direct = false;
    HostContext* hc = contextFor(p, guestContext);
    if (!hc) return false;
    if (tls.ctx != hc) bind(p, hc);
    p.pictures().framed(hc);
    const bool leftOut = std::exchange(hc->leftOut, false);
    hc->leavesOutFbo = 0;
    if (const int64_t begun = std::exchange(hc->begunNs, 0); begun && !leftOut) {
        const double took = double(phoneNs() - begun);
        hc->usualNs = hc->usualNs > 0 ? hc->usualNs * 0.8 + took * 0.2 : took;
    }
    const uint32_t rb = uint32_t(hgGetInt(hc, kRenderbufferBinding));
    Drawable d;
    uint32_t rbName = rb;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = st.drawables.find(key2(hc->guestSharegroup, rb));
        if (it != st.drawables.end()) { it->second.presentedBy = hc; d = it->second; }
        else {
            // Some apps unbind the renderbuffer before presenting; use the share group's only drawable.
            for (auto& [k, v] : st.drawables)
                if (uint32_t(k >> 32) == hc->guestSharegroup && v.layer) { v.presentedBy = hc; d = v; rbName = uint32_t(k); break; }
        }
    }
    if (hgDebugLevel >= 2) {
        const int32_t currFb = hgGetInt(hc, kFramebufferBinding);
        p.log(LogLevel::Debug, "GL --- present rb " + std::to_string(rbName) +
              ", fbo bound: " + std::to_string(currFb) +
              ", rb bound: " + std::to_string(rb));
    }
    if (!d.layer || d.width <= 0 || d.height <= 0) return false;
    if (hc->trace) {
        // Draw calls since the previous present, from any context of the process (a
        // worker thread may draw while the main thread presents).
        auto& pf = p.perf();
        uint64_t frameDraws;
        {
            std::lock_guard<std::mutex> lk(st.mu);   // presents can race on two threads
            const uint64_t total = pf.glDraws.load();
            frameDraws = total - st.drawsAtPresent;
            st.drawsAtPresent = total;
        }
        pf.glLastFrameDraws = frameDraws;
        pf.glPresents++;
        if (!frameDraws) pf.glEmptyPresents++;
    }
    p.effects().draw(hc, rbName, d.width, d.height);
    layer = d.layer;
    width = d.width;
    height = d.height;
    // Per process: a later session in the same app (Test All Games) starts at frame 1 again.
    const int n = st.presents + 1;
    std::string probe;
    const bool sample = n == 1 || n == 30 || n == 60 || n == 120 || n == 300 || n == 600 || (n > 600 && n % 1800 == 0);
    if (sample && !leftOut && hasReadbackFns(hc)) {
        // Diagnostic: sample the frame before it goes to the display, so a blank
        // screen can be told apart from a frame the GPU really rendered black.
        GuestErrorScope quiet(hc);
        const FbBindings saved = saveFbBindings(hc);
        const FbFns fb = fbFns(hc);
        if (!hc->readFbo) fb.gen(1, &hc->readFbo);
        fb.bind(kFramebuffer, hc->readFbo);
        fb.attach(kFramebuffer, kColorAttachment0, kRenderbuffer, rbName);
        if (hc->fn.glFlush) hc->fn.glFlush();

        uint64_t sum[3] = {}, lit = 0;
        const TightPack tight(hc);
        for (int gy = 0; gy < 8; ++gy)
            for (int gx = 0; gx < 8; ++gx) {
                uint8_t px[4] = {};
                hc->fn.glReadPixels(int32_t((gx * 2 + 1) * width / 16), int32_t((gy * 2 + 1) * height / 16), 1, 1, kRgba, kUnsignedByte, px);
                sum[0] += px[0]; sum[1] += px[1]; sum[2] += px[2];
                if (px[0] > 8 || px[1] > 8 || px[2] > 8) ++lit;
            }

        restoreFbBindings(hc, saved);

        probe = " (average rgb " + std::to_string(sum[0] / 64) + "," + std::to_string(sum[1] / 64) + "," +
                std::to_string(sum[2] / 64) + ", " + std::to_string(lit) + "/64 samples lit; " + memoryNote() + ")";
    }
    if (st.keepFrame && !leftOut && hasReadbackFns(hc) && st.keepFrame.exchange(false)) {
        try {
            Pixels frame{width, height, {}, true};
            readDrawable(hc, rbName, width, height, frame.rgba);
            std::lock_guard<std::mutex> lk(st.mu);
            // Until UIKit has placed the layer it fills the screen, as the player shows it.
            const float whole[6] = {1.0f / float(width), 0, 0, 1.0f / float(height), 0, 0};
            const auto at = st.placed.find(layer);
            std::copy_n(at == st.placed.end() ? whole : at->second.unit, 6, st.keptUnit);
            st.kept = std::move(frame);
        } catch (const std::bad_alloc&) {   // it's for the player's pages: the game goes on without it
            p.log(LogLevel::Warning, "GPU: no memory for a picture of the game (" + memoryNote() + ")");
        }
    }
    // Pace direct presents to the 60 Hz display. Apple's driver blocks a game that
    // presents faster; here such a game (Angry Birds renders in a tight loop)
    // would spin at thousands of frames a second and burn the battery.
    {
        using Clock = std::chrono::steady_clock;
        const auto now = Clock::now();
        int64_t until = 0;
        { std::lock_guard<std::mutex> lk(st.mu); until = st.pacer.next(GuestClock::nowNs()); }   // two threads may present
        if (until) {
            GuestClock::sleepUntil(GuestClock::time_point(GuestClock::duration(until)), [&] { return p.stopping(); }, std::chrono::milliseconds(50));
            p.perf().presentWaitNs += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - now).count());
        }
    }
    const auto callStart = std::chrono::steady_clock::now();
    const int64_t callStartNs = std::chrono::duration_cast<std::chrono::nanoseconds>(callStart.time_since_epoch()).count();
    // Fast forward: more pictures than the display shows. One that it has no time for isn't handed over, as the driver would
    // make the game wait for the display.
    bool unseen = leftOut;
    if (GuestClock::speed() > 1 && !leftOut) {
        std::lock_guard<std::mutex> lk(st.mu);
        const auto last = st.shownNs.find(layer);
        unseen = last != st.shownNs.end() && callStartNs - last->second < kDisplayNs;
    }
    if (unseen) {
        if (hc->fn.glFlush) hc->fn.glFlush();
        direct = true;
        return true;
    }
    const bool shown = st.platform->presentDirect(hc->handle, d.layer);
    const auto callEnd = std::chrono::steady_clock::now();
    p.perf().presentCalls += 1;   // every attempt, shown or not
    p.perf().presentCallNs += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(callEnd - callStart).count());
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (shown) st.shownNs[layer] = callStartNs;
        else st.shownNs.erase(layer);
    }
    if (shown) {
        direct = true;
        ++st.presents;
        if (!probe.empty()) p.log(LogLevel::Info, "GPU: presented frame " + std::to_string(n) + " directly" + probe);
        return true;
    }
    {
        if (!st.toldReadback.exchange(true)) p.log(LogLevel::Warning, "GPU: direct present unavailable; reading frames back");
    }

    // Read the drawable back for the software compositor.
    if (!st.platform->finished(layer, width, height, rgba)) {
        if (!hasReadbackFns(hc)) return false;
        readDrawable(hc, rbName, width, height, rgba);
    }
    ++st.presents;   // a fallback present counts too, so the diagnostic sampling above stays rate-limited
    return true;
}

void layerGone(Process& p, uint32_t layer) {
    State& st = S(p);
    {
        std::lock_guard<std::mutex> lk(st.mu);
        for (auto it = st.drawables.begin(); it != st.drawables.end();) {
            if (it->second.layer == layer) it = st.drawables.erase(it);
            else ++it;
        }
        st.placed.erase(layer);
        st.shownNs.erase(layer);
    }
    if (st.platform) st.platform->releaseLayer(layer);
}

bool drawableUsedRect(Process& p, uint32_t layer, float out[4]) {
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    for (const auto& [k, d] : st.drawables) {
        if (d.layer != layer || d.width <= 0 || d.height <= 0 || d.used[2] < 0) continue;
        out[0] = float(d.used[0]) / float(d.width);
        out[1] = float(d.height - d.used[3]) / float(d.height);   // top-left origin, as the layer is shown
        out[2] = float(d.used[2]) / float(d.width);
        out[3] = float(d.height - d.used[1]) / float(d.height);
        return true;
    }
    return false;
}

void layerPlaced(Process& p, uint32_t layer, const float m[6], float bx, float by, float bw, float bh, int surfaceW,
                 int surfaceH) {
    State& st = S(p);
    if (!st.platform || surfaceW <= 0 || surfaceH <= 0 || bw <= 0 || bh <= 0) return;
    int w = 0, h = 0;
    Placement next;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        for (const auto& [k, d] : st.drawables)
            if (d.layer == layer) { w = d.width; h = d.height; break; }
        if (w <= 0 || h <= 0) return;
        // drawable pixels -> layer bounds (points) -> surface pixels -> unit square
        const float sx = bw / float(w), sy = bh / float(h), ux = 1.0f / float(surfaceW), uy = 1.0f / float(surfaceH);
        next.unit[0] = sx * m[0] * ux;
        next.unit[1] = sx * m[1] * uy;
        next.unit[2] = sy * m[2] * ux;
        next.unit[3] = sy * m[3] * uy;
        next.unit[4] = (bx * m[0] + by * m[2] + m[4]) * ux;
        next.unit[5] = (bx * m[1] + by * m[3] + m[5]) * uy;
        auto it = st.placed.find(layer);
        if (it != st.placed.end()) {
            bool same = true;
            for (int i = 0; i < 6; ++i) same = same && std::fabs(it->second.unit[i] - next.unit[i]) < 1e-5f;
            if (same) return;
        }
        st.placed[layer] = next;
    }
    char buf[160];
    std::snprintf(buf, sizeof buf, "GPU: drawable %dx%d placed at [%.4g %.4g %.4g %.4g %.4g %.4g] of the screen", w, h,
                  next.unit[0], next.unit[1], next.unit[2], next.unit[3], next.unit[4], next.unit[5]);
    p.log(LogLevel::Info, buf);
    st.platform->layerGeometry(layer, next.unit);
}

// ------------------------------------------------------------ registration ---

static void chain(Process& p, const std::string& symbol, void (*host)(Ctx&)) {
    auto soft = p.hostFunctionFor(symbol);
    p.defineFunction(symbol, [soft, host](Ctx& x) {
        if (!soft || hgUseHost(x)) host(x);
        else soft(x.cpu);
    });
    // A labelled software stub may now dispatch to a driver, but context-based
    // software fallback and missing driver entry points still limit support.
    if (auto record = supportRegistry(p).find(symbol)) {
        record->status = SupportStatus::Approx;
        record->provenance = "Host GL dispatch when eligible; fallback: " + record->provenance;
        supportRegistry(p).record(std::move(*record));
    }
}

uint32_t hg_glGetError(Ctx& x) {
    HostContext* hc = hgCurrent(x);
    if (!hc || !hc->fn.glGetError) { hgMissing(x, hc, "glGetError"); return 0; }
    if (const uint32_t kept = hc->guestError) { hc->guestError = 0; return kept; }
    return hc->fn.glGetError();
}

void hg_glBindFramebuffer(Ctx& x, uint32_t a_target, uint32_t a_framebuffer) {
    HostContext* hc = currentHostContext();
    if (!hc || !hc->fn.glBindFramebuffer) { hgMissing(x, hc, "glBindFramebuffer"); return; }
    State& st = S(x.proc);
    std::unique_lock<std::mutex> lk(st.mu);
    
    uint32_t screenFbo = 0;
    if (auto it = st.contexts.find(hc->guestContext); it != st.contexts.end()) {
        screenFbo = it->second->readFbo;
        if (a_framebuffer != 0 && a_target != kReadFramebuffer) it->second->boundFbo = a_framebuffer;
    }
    if (a_framebuffer == 0 && screenFbo != 0) a_framebuffer = screenFbo;

    if (a_target != kReadFramebuffer) hc->boundFbo = a_framebuffer;
    hc->readsOtherFbo = a_target != kFramebuffer;
    hc->fn.glBindFramebuffer(a_target, a_framebuffer);
    lk.unlock();   // hgAfter may log, which calls into the host
    if (hgDebug || hc->trace) hgAfter(x, hc, "glBindFramebuffer", [&] { return hgArgs(a_target, a_framebuffer); });
    reapplyScaledViewport(x.proc, hc);
}

void hg_glBindFramebufferOES(Ctx& x, uint32_t a_target, uint32_t a_framebuffer) {
    HostContext* hc = currentHostContext();
    if (!hc || !hc->fn.glBindFramebufferOES) { hgMissing(x, hc, "glBindFramebufferOES"); return; }
    State& st = S(x.proc);
    std::unique_lock<std::mutex> lk(st.mu);

    uint32_t screenFbo = 0;
    if (auto it = st.contexts.find(hc->guestContext); it != st.contexts.end()) {
        screenFbo = it->second->readFbo;
        if (a_framebuffer != 0 && a_target != kReadFramebuffer) it->second->boundFbo = a_framebuffer;
    }
    if (a_framebuffer == 0 && screenFbo != 0) a_framebuffer = screenFbo;

    if (a_target != kReadFramebuffer) hc->boundFbo = a_framebuffer;
    hc->readsOtherFbo = a_target != kFramebuffer;
    hc->fn.glBindFramebufferOES(a_target, a_framebuffer);
    lk.unlock();   // hgAfter may log, which calls into the host
    if (hgDebug || hc->trace) hgAfter(x, hc, "glBindFramebufferOES", [&] { return hgArgs(a_target, a_framebuffer); });
    reapplyScaledViewport(x.proc, hc);
}

void hg_glUseProgram(Ctx& x, uint32_t a_program) {
    HostContext* hc = currentHostContext();
    if (!hc || !hc->fn.glUseProgram) { hgMissing(x, hc, "glUseProgram"); return; }
    State& st = S(x.proc);
    std::unique_lock<std::mutex> lk(st.mu);
    if (auto it = st.contexts.find(hc->guestContext); it != st.contexts.end()) {
        it->second->currentProgram = a_program;
    }
    hc->currentProgram = a_program;
    hc->fn.glUseProgram(a_program);
    lk.unlock();   // hgAfter may log, which calls into the host
    if (hgDebug || hc->trace) hgAfter(x, hc, "glUseProgram", [&] { return hgArgs(a_program); });
}

void registerFunctions(Process& p) {
    ready(p);
    // glGetString stays on the software path: the strings describe the iOS GPU
    // the app expects (vendor, renderer, extensions), not the host's.
// Each entry point keeps the software implementation it replaces, for contexts
// that couldn't get a host context (e.g. an API the driver lacks).
#define HOSTGL_REG(name) chain(p, "_" #name, [](Ctx& x) { callWrapped<&hg_##name>(x); });
#define HOSTGL_REGISTER
#include "runtime/gl/HostGLTable.inc"
#undef HOSTGL_REGISTER
#undef HOSTGL_REG
    // ES 1.1 fixed-point entry points.
    chain(p, "_glAlphaFuncx", [](Ctx& x) { callWrapped<&hgx_alphaFuncx>(x); });
    chain(p, "_glClearColorx", [](Ctx& x) { callWrapped<&hgx_clearColorx>(x); });
    chain(p, "_glClearDepthx", [](Ctx& x) { callWrapped<&hgx_clearDepthx>(x); });
    chain(p, "_glClipPlanex", [](Ctx& x) { callWrapped<&hgx_clipPlanex>(x); });
    chain(p, "_glColor4x", [](Ctx& x) { callWrapped<&hgx_color4x>(x); });
    chain(p, "_glDepthRangex", [](Ctx& x) { callWrapped<&hgx_depthRangex>(x); });
    chain(p, "_glFogx", [](Ctx& x) { callWrapped<&hgx_fogx>(x); });
    chain(p, "_glFogxv", [](Ctx& x) { callWrapped<&hgx_fogxv>(x); });
    chain(p, "_glFrustumx", [](Ctx& x) { callWrapped<&hgx_frustumx>(x); });
    chain(p, "_glGetFixedv", [](Ctx& x) { callWrapped<&hgx_getFixedv>(x); });
    chain(p, "_glLightModelx", [](Ctx& x) { callWrapped<&hgx_lightModelx>(x); });
    chain(p, "_glLightModelxv", [](Ctx& x) { callWrapped<&hgx_lightModelxv>(x); });
    chain(p, "_glLightx", [](Ctx& x) { callWrapped<&hgx_lightx>(x); });
    chain(p, "_glLightxv", [](Ctx& x) { callWrapped<&hgx_lightxv>(x); });
    chain(p, "_glLineWidthx", [](Ctx& x) { callWrapped<&hgx_lineWidthx>(x); });
    chain(p, "_glLoadMatrixx", [](Ctx& x) { callWrapped<&hgx_loadMatrixx>(x); });
    chain(p, "_glMaterialx", [](Ctx& x) { callWrapped<&hgx_materialx>(x); });
    chain(p, "_glMaterialxv", [](Ctx& x) { callWrapped<&hgx_materialxv>(x); });
    chain(p, "_glMultMatrixx", [](Ctx& x) { callWrapped<&hgx_multMatrixx>(x); });
    chain(p, "_glMultiTexCoord4x", [](Ctx& x) { callWrapped<&hgx_multiTexCoord4x>(x); });
    chain(p, "_glNormal3x", [](Ctx& x) { callWrapped<&hgx_normal3x>(x); });
    chain(p, "_glOrthox", [](Ctx& x) { callWrapped<&hgx_orthox>(x); });
    chain(p, "_glPointParameterx", [](Ctx& x) { callWrapped<&hgx_pointParameterx>(x); });
    chain(p, "_glPointParameterxv", [](Ctx& x) { callWrapped<&hgx_pointParameterxv>(x); });
    chain(p, "_glPointSizex", [](Ctx& x) { callWrapped<&hgx_pointSizex>(x); });
    chain(p, "_glPolygonOffsetx", [](Ctx& x) { callWrapped<&hgx_polygonOffsetx>(x); });
    chain(p, "_glRotatex", [](Ctx& x) { callWrapped<&hgx_rotatex>(x); });
    chain(p, "_glSampleCoveragex", [](Ctx& x) { callWrapped<&hgx_sampleCoveragex>(x); });
    chain(p, "_glScalex", [](Ctx& x) { callWrapped<&hgx_scalex>(x); });
    chain(p, "_glTexEnvx", [](Ctx& x) { callWrapped<&hgx_texEnvx>(x); });
    chain(p, "_glTexEnvxv", [](Ctx& x) { callWrapped<&hgx_texEnvxv>(x); });
    chain(p, "_glTexParameterx", [](Ctx& x) { callWrapped<&hgx_texParameterx>(x); });
    chain(p, "_glTexParameterxv", [](Ctx& x) { callWrapped<&hgx_texParameterxv>(x); });
    chain(p, "_glTranslatex", [](Ctx& x) { callWrapped<&hgx_translatex>(x); });
    chain(p, "_glFenceSync", [](Ctx& x) { callWrapped<&hg_glFenceSyncAPPLE>(x); });
    chain(p, "_glGetBufferPointerv", [](Ctx& x) { callWrapped<&hg_glGetBufferPointervOES>(x); });
    chain(p, "_glIsSync", [](Ctx& x) { callWrapped<&hg_glIsSyncAPPLE>(x); });
    chain(p, "_glDeleteSync", [](Ctx& x) { callWrapped<&hg_glDeleteSyncAPPLE>(x); });
    chain(p, "_glClientWaitSync", [](Ctx& x) { callWrapped<&hg_glClientWaitSyncAPPLE>(x); });
    chain(p, "_glWaitSync", [](Ctx& x) { callWrapped<&hg_glWaitSyncAPPLE>(x); });
    chain(p, "_glGetSynciv", [](Ctx& x) { callWrapped<&hg_glGetSyncivAPPLE>(x); });
    p.log(LogLevel::Info, std::string("GPU: OpenGL ES calls go to the host driver (") + S(p).platform->name() + ")");
}

void setScreenFbo(Process& p, uint32_t guestContext, uint32_t fbo) {
    State& st = S(p);
    std::lock_guard<std::mutex> lk(st.mu);
    if (auto it = st.contexts.find(guestContext); it != st.contexts.end()) {
        it->second->readFbo = fbo; // repurposing readFbo or we can add screenFbo
    }
}
} // namespace Hydrogen::Runtime::HostGL


