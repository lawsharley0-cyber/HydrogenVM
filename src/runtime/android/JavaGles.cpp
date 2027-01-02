// HydrogenVM — Android GLSurfaceView, EGL10/GL10, and GLES20 Java bindings forwarding to HostGL.
#include "runtime/android/Jni.hpp"
#include "runtime/android/Etc1.hpp"
#include "runtime/android/JavaViews.hpp"
#include "runtime/android/dex/Drawing.hpp"
#include "runtime/android/dex/Heap.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include "runtime/android/Surface.hpp"
#include "runtime/Heap.hpp"
#include <algorithm>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace Hydrogen::Runtime::Android {
namespace {

struct GuestScratch;

struct GlViewState {
    explicit GlViewState(Process&) {}
    std::mutex mu;
    jobject view = 0;
    uint32_t version = 1;   // of OpenGL ES, as setEGLContextClientVersion said
    jobject renderer = 0;
    std::deque<jobject> events;
    std::unique_ptr<GuestScratch> vtxScratch;
    std::unique_ptr<GuestScratch> colScratch;
    std::unique_ptr<GuestScratch> texScratch;
};

// Temporary guest-heap allocation for passing Java arrays / non-direct buffers / strings into glFn.
struct GuestScratch {
    Process& proc;
    uint32_t addr = 0;
    GuestScratch(Process& p, uint32_t bytes) : proc(p), addr(p.heap().allocZeroed(std::max<uint32_t>(bytes, 16))) {}
    ~GuestScratch() { if (addr) proc.heap().free(addr); }
    GuestScratch(const GuestScratch&) = delete;
    GuestScratch& operator=(const GuestScratch&) = delete;
};

// Resolve a java.nio.Buffer (direct or array-backed) to a guest pointer. If the buffer is
// non-direct, stages its remaining bytes into `scratch` (caller must copy back if it's an out-param).
struct BufferSpan {
    uint32_t addr = 0;
    uint32_t bytes = 0;
    uint32_t elemSize = 1;
    uint32_t byteOffset = 0;
    jobject backingArray = 0;
    bool direct = false;
    std::unique_ptr<GuestScratch> scratch;
};

BufferSpan resolveBuffer(Jni& j, Ctx& x, jobject bufHandle, bool copyIn) {
    BufferSpan out;
    if (!bufHandle) return out;
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(bufHandle);
    if (!o) return out;
    if (o->fields.count("hvm.address")) {
        const uint32_t base = uint32_t(o->fields["hvm.address"]);
        const uint32_t cap = uint32_t(o->fields["hvm.capacity"]);
        const uint32_t pos = uint32_t(o->fields["hvm.position"]);
        const uint32_t lim = o->fields.count("hvm.limit") ? uint32_t(o->fields["hvm.limit"]) : cap;
        const uint32_t esz = o->fields.count("hvm.elemSize") ? uint32_t(o->fields["hvm.elemSize"]) : 1u;
        out.direct = true;
        out.elemSize = esz;
        out.addr = base + pos * esz;
        out.bytes = (lim > pos ? lim - pos : 0) * esz;
        return out;
    }
    // Fallback for non-direct buffers (ByteBuffer.wrap / allocate): copy bytes via host scratch.
    // JavaUi stores NioBuf in o->host; if it's not a direct buffer, check if it's a raw byte[].
    if (o->elem) {
        out.backingArray = bufHandle;
        out.bytes = uint32_t(o->data.size());
        out.scratch = std::make_unique<GuestScratch>(x.proc, out.bytes);
        out.addr = out.scratch->addr;
        if (copyIn && out.bytes) std::memcpy(x.mem.host(out.addr), o->data.data(), out.bytes);
    }
    return out;
}

uint32_t glCall(Ctx& x, const char* name, std::initializer_list<uint32_t> args) {
    const auto own = x.proc.lookupSymbol(std::string("android:") + name);   // what an Android library gets, where that differs (ETC1, framebuffer 0)
    const uint32_t fn = own ? *own : glFn(x.proc, name);
    return fn ? uint32_t(x.proc.callGuest(x.cpu, fn, args)) : 0u;
}

// Helper for glGenBuffers / glGenTextures / glDeleteBuffers / glDeleteTextures / glGenFramebuffers...
void glIntArrayOut(Jni& j, Ctx& x, const char* fn, int32_t n, jobject arrHandle, int32_t offset) {
    if (n <= 0 || offset < 0) return;
    GuestScratch s(x.proc, uint32_t(n) * 4u);
    glCall(x, fn, {uint32_t(n), s.addr});
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* arr = j.get(arrHandle)) {
        const size_t byteOff = size_t(offset) * 4;
        const size_t bytes = size_t(n) * 4;
        if (byteOff + bytes <= arr->data.size())
            std::memcpy(arr->data.data() + byteOff, x.mem.host(s.addr), bytes);
    }
}

void glIntArrayIn(Jni& j, Ctx& x, const char* fn, int32_t n, jobject arrHandle, int32_t offset) {
    if (n <= 0 || offset < 0) return;
    GuestScratch s(x.proc, uint32_t(n) * 4u);
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* arr = j.get(arrHandle)) {
            const size_t byteOff = size_t(offset) * 4;
            const size_t bytes = size_t(n) * 4;
            if (byteOff + bytes <= arr->data.size())
                std::memcpy(x.mem.host(s.addr), arr->data.data() + byteOff, bytes);
        }
    }
    glCall(x, fn, {uint32_t(n), s.addr});
}


// ------------------------------------------------------------------------- EGL for a game's own drawing thread ---

uint32_t eglCall(Ctx& x, const char* name, const std::vector<uint32_t>& args) {
    const auto at = x.proc.lookupSymbol(std::string("android:") + name);
    if (!at) throw std::runtime_error(std::string("Android: no EGL function ") + name);
    // GLSurfaceView has no second try: a game that tells it OpenGL ES 3 ends when that is refused.
    if (args.size() == 4 && args[3] && std::string_view(name) == "eglCreateContext")
        for (uint32_t i = args[3]; x.mem.read<uint32_t>(i) != 0x3038; i += 8)   // EGL_NONE
            if (x.mem.read<uint32_t>(i) == 0x3098 && x.mem.read<uint32_t>(i + 4) >= 3) x.proc.service<Library>().gles3Loaded = true;   // EGL_CONTEXT_CLIENT_VERSION
    return uint32_t(x.proc.callGuest(x.cpu, *at, args));
}
struct Ints {   // a Java int[] where the native function can reach it
    Jni& j;
    Ctx& x;
    jobject array;
    size_t from, count = 0;
    GuestScratch at;
    static size_t lengthOf(Jni& j, jobject array) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        const JObject* o = j.get(array);
        return o ? o->data.size() / 4 : 0;
    }
    Ints(Jni& jni, Ctx& ctx, jobject a, size_t offset) : j(jni), x(ctx), array(a), from(offset), count(lengthOf(jni, a)), at(ctx.proc, uint32_t(std::max<size_t>(count, 1) * 4 + 4)) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (const JObject* o = j.get(array); o && count) std::memcpy(x.mem.host(at.addr), o->data.data(), count * 4);
        x.mem.write<uint32_t>(at.addr + uint32_t(count) * 4, 0x3038);   // EGL_NONE, should the game's be missing
    }
    uint32_t address() const { return count > from ? at.addr + uint32_t(from) * 4 : 0; }
    void back() {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(array); o && o->data.size() >= count * 4 && count) std::memcpy(o->data.data(), x.mem.host(at.addr), count * 4);
    }
};
// EGL10 is javax.microedition's (with an object to ask, and -1 for no offsets), EGL14 is android.opengl's.
struct EglKind { std::string owner, folder; bool offsets; };
uint32_t eglHandle(Jni& j, jobject o) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    const JObject* one = j.get(o);
    const auto at = one ? one->fields.find("hvm.egl") : std::map<std::string, uint64_t>::const_iterator{};
    return one && at != one->fields.end() ? uint32_t(at->second) : 0;
}
jobject eglObject(Jni& j, const EglKind& kind, const char* type, uint32_t handle) {   // one for each handle: games compare them
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    auto& kept = j.staticFields["hvm.egl." + kind.folder + type + std::to_string(handle)];
    if (!kept) {
        kept = j.newObject(kind.folder + type);
        j.get(jobject(kept))->permanent = true, j.get(jobject(kept))->fields["hvm.egl"] = handle;
    }
    return jobject(kept);
}
void registerEglKind(Jni& j, const EglKind& kind) {
    const std::string D = "L" + kind.folder + "EGLDisplay;", C = "L" + kind.folder + "EGLConfig;", X = "L" + kind.folder + "EGLContext;", S = "L" + kind.folder + "EGLSurface;", at = kind.offsets ? "I" : "";
    const auto offset = [kind](const std::vector<JValue>& a, size_t i) { return kind.offsets ? size_t(uint32_t(a[i])) : 0; };
    const auto add = [&](const char* name, const std::string& sig, JMethod work) { j.method(kind.owner, name, sig, std::move(work)); };
    for (const auto& [name, type] : {std::pair{"EGL_NO_CONTEXT", "EGLContext"}, {"EGL_NO_DISPLAY", "EGLDisplay"}, {"EGL_NO_SURFACE", "EGLSurface"}}) j.staticFields[kind.owner + "." + name] = eglObject(j, kind, type, 0);
    for (const char* type : {"EGLDisplay", "EGLContext", "EGLSurface", "EGLConfig"}) {
        j.superclasses[kind.folder + type] = "java/lang/Object";
        // Which one it is: EGL14's wrappers made from the same handle are equal.
        j.method(kind.folder + type, "equals", "(Ljava/lang/Object;)Z", [](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(self == jobject(a[0]) || (a[0] && eglHandle(j, self) == eglHandle(j, jobject(a[0])))); });
        j.method(kind.folder + type, "hashCode", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(eglHandle(j, self)); });
    }

    add("eglGetDisplay", (kind.offsets ? "(I)" : "(Ljava/lang/Object;)") + D, [kind](Jni& j, Ctx& x, jobject, const auto&) { return JValue(eglObject(j, kind, "EGLDisplay", eglCall(x, "eglGetDisplay", {0}))); });
    add("eglInitialize", "(" + D + (kind.offsets ? "[II[II)Z" : "[I)Z"), [kind](Jni& j, Ctx& x, jobject, const auto& a) {
        Ints major(j, x, jobject(a[1]), kind.offsets ? uint32_t(a[2]) : 0);
        if (kind.offsets) {
            Ints minor(j, x, jobject(a[3]), uint32_t(a[4]));
            const JValue done = eglCall(x, "eglInitialize", {eglHandle(j, jobject(a[0])), major.address(), minor.address()});
            return major.back(), minor.back(), done;
        }
        const JValue done = eglCall(x, "eglInitialize", {eglHandle(j, jobject(a[0])), major.address(), major.count > 1 ? major.address() + 4 : 0});
        return major.back(), done;
    });
    add("eglTerminate", "(" + D + ")Z", [](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(eglCall(x, "eglTerminate", {eglHandle(j, jobject(a[0]))})); });
    add("eglGetError", "()I", [](Jni&, Ctx& x, jobject, const auto&) { return JValue(eglCall(x, "eglGetError", {})); });
    add("eglQueryString", "(" + D + "I)Ljava/lang/String;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const uint32_t text = eglCall(x, "eglQueryString", {eglHandle(j, jobject(a[0])), uint32_t(a[1])});
        return JValue(text ? j.newString(x.proc.readCString(text)) : 0);
    });
    const auto configs = [kind](Jni& j, Ctx& x, jobject list, size_t from, int32_t size, Ints& count, const auto& ask) {
        GuestScratch found(x.proc, uint32_t(std::clamp(size, 1, 64)) * 4);
        const JValue done = ask(list ? found.addr : 0, list ? std::min(size, 64) : 0, count.address());
        count.back();
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = list && done ? j.get(list) : nullptr)
            for (uint32_t i = 0; i < x.mem.template read<uint32_t>(count.address()) && from + i < o->refs.size(); ++i) {
                const jobject one = eglObject(j, kind, "EGLConfig", x.mem.template read<uint32_t>(found.addr + i * 4));
                j.get(list)->refs[from + i] = one;
            }
        return done;
    };
    add("eglChooseConfig", "(" + D + "[I" + at + "[" + C + at + "I[I" + at + ")Z", [kind, configs](Jni& j, Ctx& x, jobject, const auto& a) {
        const size_t step = kind.offsets ? 1 : 0;
        Ints want(j, x, jobject(a[1]), step ? uint32_t(a[2]) : 0), count(j, x, jobject(a[4 + 2 * step]), step ? uint32_t(a[7]) : 0);
        if (!count.address()) throw Dex::JavaException{u"Ljava/lang/IllegalArgumentException;", 0, u"num_config == null"};
        return configs(j, x, jobject(a[2 + step]), step ? uint32_t(a[4]) : 0, int32_t(a[3 + 2 * step]), count, [&](uint32_t out, int32_t size, uint32_t number) {
            return JValue(eglCall(x, "eglChooseConfig", {eglHandle(j, jobject(a[0])), want.address(), out, uint32_t(size), number}));
        });
    });
    add("eglGetConfigs", "(" + D + "[" + C + at + "I[I" + at + ")Z", [kind, configs](Jni& j, Ctx& x, jobject, const auto& a) {
        const size_t step = kind.offsets ? 1 : 0;
        Ints count(j, x, jobject(a[3 + step]), step ? uint32_t(a[5]) : 0);
        if (!count.address()) throw Dex::JavaException{u"Ljava/lang/IllegalArgumentException;", 0, u"num_config == null"};
        return configs(j, x, jobject(a[1]), step ? uint32_t(a[2]) : 0, int32_t(a[2 + step]), count, [&](uint32_t out, int32_t size, uint32_t number) {
            return JValue(eglCall(x, "eglGetConfigs", {eglHandle(j, jobject(a[0])), out, uint32_t(size), number}));
        });
    });
    for (const auto& [name, type] : {std::pair{"eglGetConfigAttrib", C}, {"eglQueryContext", X}, {"eglQuerySurface", S}})
        add(name, "(" + D + type + "I[I" + at + ")Z", [name = name, offset](Jni& j, Ctx& x, jobject, const auto& a) {
            Ints out(j, x, jobject(a[3]), offset(a, 4));
            const JValue done = eglCall(x, name, {eglHandle(j, jobject(a[0])), eglHandle(j, jobject(a[1])), uint32_t(a[2]), out.address()});
            return out.back(), done;
        });
    add("eglCreateContext", "(" + D + C + X + "[I" + at + ")" + X, [kind, offset](Jni& j, Ctx& x, jobject, const auto& a) {
        Ints want(j, x, jobject(a[3]), offset(a, 4));
        return JValue(eglObject(j, kind, "EGLContext", eglCall(x, "eglCreateContext", {eglHandle(j, jobject(a[0])), eglHandle(j, jobject(a[1])), eglHandle(j, jobject(a[2])), want.address()})));
    });
    add("eglDestroyContext", "(" + D + X + ")Z", [](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(eglCall(x, "eglDestroyContext", {eglHandle(j, jobject(a[0])), eglHandle(j, jobject(a[1]))})); });
    add("eglCreateWindowSurface", "(" + D + C + "Ljava/lang/Object;[I" + at + ")" + S, [kind](Jni& j, Ctx& x, jobject, const auto& a) {
        // A Surface, a holder or a SurfaceView.
        jobject surface = jobject(a[2]);
        const std::string view = "android/view/SurfaceView", holder = "android/view/SurfaceHolder";
        const auto is = [&](const std::string& type) { return Dex::isAssignableFromJni(x.proc, Tree::classOf(j, surface), type); };
        if (is(view)) surface = jobject(j.invoke(x, j.methodId(view, "getHolder", "()Landroid/view/SurfaceHolder;", false), surface, {}));
        if (is(holder)) surface = jobject(j.invoke(x, j.methodId(holder, "getSurface", "()Landroid/view/Surface;", false), surface, {}));
        if (!is("android/view/Surface")) throw Dex::JavaException{u"Ljava/lang/UnsupportedOperationException;", 0, u"eglCreateWindowSurface() can only be called with an instance of Surface, SurfaceView or SurfaceHolder"};
        const uint32_t window = eglCall(x, "ANativeWindow_fromSurface", {0, surface});
        return JValue(eglObject(j, kind, "EGLSurface", eglCall(x, "eglCreateWindowSurface", {eglHandle(j, jobject(a[0])), eglHandle(j, jobject(a[1])), window, 0})));
    });
    add("eglCreatePbufferSurface", "(" + D + C + "[I" + at + ")" + S, [kind, offset](Jni& j, Ctx& x, jobject, const auto& a) {
        Ints want(j, x, jobject(a[2]), offset(a, 3));
        return JValue(eglObject(j, kind, "EGLSurface", eglCall(x, "eglCreatePbufferSurface", {eglHandle(j, jobject(a[0])), eglHandle(j, jobject(a[1])), want.address()})));
    });
    add("eglDestroySurface", "(" + D + S + ")Z", [](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(eglCall(x, "eglDestroySurface", {eglHandle(j, jobject(a[0])), eglHandle(j, jobject(a[1]))})); });
    add("eglSwapBuffers", "(" + D + S + ")Z", [](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(eglCall(x, "eglSwapBuffers", {eglHandle(j, jobject(a[0])), eglHandle(j, jobject(a[1]))})); });
    add("eglMakeCurrent", "(" + D + S + S + X + ")Z", [](Jni& j, Ctx& x, jobject, const auto& a) {
        return JValue(eglCall(x, "eglMakeCurrent", {eglHandle(j, jobject(a[0])), eglHandle(j, jobject(a[1])), eglHandle(j, jobject(a[2])), eglHandle(j, jobject(a[3]))}));
    });
    add("eglSwapInterval", "(" + D + "I)Z", [](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(eglCall(x, "eglSwapInterval", {eglHandle(j, jobject(a[0])), uint32_t(a[1])})); });
    add("eglGetCurrentDisplay", "()" + D, [kind](Jni& j, Ctx& x, jobject, const auto&) { return JValue(eglObject(j, kind, "EGLDisplay", eglCall(x, "eglGetCurrentDisplay", {}))); });
    add("eglGetCurrentSurface", "(I)" + S, [kind](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(eglObject(j, kind, "EGLSurface", eglCall(x, "eglGetCurrentSurface", {uint32_t(a[0])}))); });
    add("eglGetCurrentContext", "()" + X, [kind](Jni& j, Ctx& x, jobject, const auto&) {
        uint32_t now = eglCall(x, "eglGetCurrentContext", {});
        if (!now && currentSurface()) now = currentSurface()->context;   // GLSurfaceView's own
        return JValue(eglObject(j, kind, "EGLContext", now));
    });
}
void registerEgl10(Jni& j) {
    const std::string folder = "javax/microedition/khronos/egl/", owner = folder + "EGL10";
    j.superclasses[folder + "EGL11"] = owner;
    j.staticFields[owner + ".EGL_DEFAULT_DISPLAY"] = singleton(j, "java/lang/Object");
    j.method(folder + "EGLContext", "getEGL", "()Ljavax/microedition/khronos/egl/EGL;", [owner](Jni& j, Ctx&, jobject, const auto&) { return JValue(singleton(j, owner)); });
    registerEglKind(j, {owner, folder, false});
    registerEglKind(j, {"android/opengl/EGL14", "android/opengl/", true});
    j.method(folder + "EGLContext", "getGL", "()Ljavax/microedition/khronos/opengles/GL;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(singleton(j, "javax/microedition/khronos/opengles/GL10")); });
}

// ------------------------------------------------------------------------------------------------- GLUtils ---

uint32_t unpackAlignment(Ctx& x) {
    GuestScratch room(x.proc, 4);
    glCall(x, "glGetIntegerv", {0x0CF5, room.addr});
    return x.mem.read<uint32_t>(room.addr);
}

// A game's Bitmaps as textures.
void registerGlUtils(Jni& j) {
    const std::string cls = "android/opengl/GLUtils";
    struct Format { uint32_t format, type; };
    const auto formatOf = [](const Dex::Picture& p) -> Format {   // as its Config keeps the pixels
        return p.config == 2 ? Format{0x1906, 0x1401} : p.config == 4 ? Format{0x1907, 0x8363} : p.config == 5 ? Format{0x1908, 0x8033} : Format{0x1908, 0x1401};
    };
    const auto picture = [](Jni& j, Ctx& x, JValue bitmap) {
        if (!bitmap) throw Dex::JavaException{u"Ljava/lang/NullPointerException;", 0, u"GLUtils: bitmap is null"};
        auto found = Dex::pictureFromJni(x.proc, j, jobject(bitmap));
        if (!found) throw Dex::JavaException{u"Ljava/lang/IllegalArgumentException;", 0, u"bitmap is recycled"};
        return found;
    };
    for (const auto& [name, alpha] : {std::pair{"getInternalFormat", true}, {"getType", false}})
        j.method(cls, name, "(Landroid/graphics/Bitmap;)I", [=, alpha = alpha](Jni& j, Ctx& x, jobject, const auto& a) { const auto f = formatOf(*picture(j, x, a[0])); return JValue(alpha ? f.format : f.type); });
    const auto give = [=](Jni& j, Ctx& x, uint32_t target, uint32_t level, uint32_t inside, JValue bitmap, int32_t type, int32_t border) {
        const auto p = picture(j, x, bitmap);
        const Format f = formatOf(*p);
        const auto bytes = p->bytes();
        GuestScratch room(x.proc, uint32_t(bytes.size()));
        std::memcpy(x.mem.host(room.addr), bytes.data(), bytes.size());
        const uint32_t was = unpackAlignment(x);
        glCall(x, "glPixelStorei", {0x0CF5, 1});
        glCall(x, "glTexImage2D", {target, level, inside ? inside : f.format, uint32_t(p->image->width), uint32_t(p->image->height), uint32_t(border), f.format, type < 0 ? f.type : uint32_t(type), room.addr});
        glCall(x, "glPixelStorei", {0x0CF5, was});
        return JValue(0);
    };
    j.method(cls, "texImage2D", "(IILandroid/graphics/Bitmap;I)V", [give](Jni& j, Ctx& x, jobject, const auto& a) { return give(j, x, uint32_t(a[0]), uint32_t(a[1]), 0, a[2], -1, int32_t(a[3])); });
    j.method(cls, "texImage2D", "(IIILandroid/graphics/Bitmap;I)V", [give](Jni& j, Ctx& x, jobject, const auto& a) { return give(j, x, uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), a[3], -1, int32_t(a[4])); });
    j.method(cls, "texImage2D", "(IIILandroid/graphics/Bitmap;II)V", [give](Jni& j, Ctx& x, jobject, const auto& a) { return give(j, x, uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), a[3], int32_t(a[4]), int32_t(a[5])); });
    const auto part = [=](Jni& j, Ctx& x, const auto& a) {
        const auto p = picture(j, x, a[4]);
        const Format f = formatOf(*p);
        const auto bytes = p->bytes();
        GuestScratch room(x.proc, uint32_t(bytes.size()));
        std::memcpy(x.mem.host(room.addr), bytes.data(), bytes.size());
        const uint32_t was = unpackAlignment(x);
        glCall(x, "glPixelStorei", {0x0CF5, 1});
        glCall(x, "glTexSubImage2D", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3]), uint32_t(p->image->width), uint32_t(p->image->height), a.size() > 5 ? uint32_t(a[5]) : f.format, a.size() > 6 ? uint32_t(a[6]) : f.type, room.addr});
        glCall(x, "glPixelStorei", {0x0CF5, was});
        return JValue(0);
    };
    j.method(cls, "texSubImage2D", "(IIIILandroid/graphics/Bitmap;)V", [part](Jni& j, Ctx& x, jobject, const auto& a) { return part(j, x, a); });
    j.method(cls, "texSubImage2D", "(IIIILandroid/graphics/Bitmap;II)V", [part](Jni& j, Ctx& x, jobject, const auto& a) { return part(j, x, a); });
    j.method(cls, "getEGLErrorString", "(I)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) {
        static const char* const names[] = {"EGL_SUCCESS", "EGL_NOT_INITIALIZED", "EGL_BAD_ACCESS", "EGL_BAD_ALLOC", "EGL_BAD_ATTRIBUTE", "EGL_BAD_CONFIG", "EGL_BAD_CONTEXT", "EGL_BAD_CURRENT_SURFACE",
                                           "EGL_BAD_DISPLAY", "EGL_BAD_MATCH", "EGL_BAD_NATIVE_PIXMAP", "EGL_BAD_NATIVE_WINDOW", "EGL_BAD_PARAMETER", "EGL_BAD_SURFACE", "EGL_CONTEXT_LOST"};
        const uint32_t error = uint32_t(a[0]);
        char hex[16];
        std::snprintf(hex, sizeof(hex), "0x%x", error);
        return JValue(j.newString(error - 0x3000 < std::size(names) ? names[error - 0x3000] : hex));
    });
}

} // namespace

jobject glSurfaceViewRenderer(Process& p) {
    auto& st = p.service<GlViewState>();
    std::lock_guard<std::mutex> lk(st.mu);
    return st.renderer;
}

uint32_t glSurfaceViewVersion(Process& p) {
    auto& st = p.service<GlViewState>();
    std::lock_guard<std::mutex> lk(st.mu);
    return st.version;
}

void drainGlSurfaceViewEvents(Jni& j, Ctx& x) {
    auto& st = x.proc.service<GlViewState>();
    std::deque<jobject> batch;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        batch.swap(st.events);
    }
    const uint32_t runId = j.methodId("java/lang/Runnable", "run", "()V", false);
    for (jobject r : batch) {
        if (r) j.invoke(x, runId, r, {});
    }
}

// The methods of Android's own OpenGL classes ("Boot into Android"), and GLES30 to GLES32 for both engines: the same functions
// as a library calls, so what a method takes says how. Nothing for other classes, and for functions that aren't there.
std::optional<JValue> javaGl(Jni& j, Ctx& x, const std::string& cls, std::string name, const std::string& sig, const std::vector<JValue>& a) {
    if (cls != "com/google/android/gles_jni/GLImpl" && !cls.starts_with("android/opengl/GLES")) return std::nullopt;
    if (name == "_nativeClassInit") return JValue(0);
    const size_t end = sig.find(')');
    if (name.starts_with("_gl")) name.erase(0, 1);   // as GLImpl has those that check their buffer first
    if (!name.starts_with("gl") || end == std::string::npos) return std::nullopt;
    const bool bounded = name.ends_with("Bounds");   // the last number says how much is left in the buffer
    if (bounded) name.resize(name.size() - 6);
    if (!x.proc.lookupSymbol("android:" + name) && !x.proc.lookupSymbol("_" + name)) return std::nullopt;
    const bool sync = name.ends_with("Sync") || name == "glGetSynciv";   // a GLsync is a long for Java and a pointer here
    struct Lent {
        jobject array;
        GuestScratch at;
        size_t bytes;
        Lent(Process& p, jobject of, size_t size) : array(of), at(p, uint32_t(size) + 16), bytes(size) {}
    };
    std::vector<std::unique_ptr<Lent>> lent;
    std::vector<BufferSpan> buffers;
    std::vector<uint32_t> words;
    size_t n = 0;
    for (size_t at = 1; at < end && n < a.size(); ++n) {
        const size_t from = at;
        while (sig[at] == '[') ++at;
        at = sig[at] == 'L' ? sig.find(';', at) + 1 : at + 1;
        const std::string type = sig.substr(from, at - from);
        if (type == "[Ljava/lang/String;") {   // all of it: their addresses, and the texts after those
            std::vector<std::string> texts;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (const JObject* o = j.get(jobject(a[n]))) for (const auto one : o->refs) texts.push_back(one ? j.string(jobject(one)) : "");
            }
            size_t size = 4 * texts.size();
            for (const auto& text : texts) size += text.size() + 1;
            auto all = std::make_unique<Lent>(x.proc, 0, size);
            uint32_t to = all->at.addr + uint32_t(4 * texts.size());
            for (size_t i = 0; i < texts.size(); ++i) {
                x.mem.write<uint32_t>(all->at.addr + uint32_t(4 * i), to);
                std::memcpy(x.mem.host(to), texts[i].c_str(), texts[i].size() + 1);
                to += uint32_t(texts[i].size()) + 1;
            }
            words.push_back(uint32_t(texts.size()));   // C is told how many, Java knows
            words.push_back(all->at.addr);
            lent.push_back(std::move(all));
        } else if (type == "J" && !(sync && n == 0)) {
            if (words.size() % 2) words.push_back(0);
            words.push_back(uint32_t(a[n]));
            words.push_back(uint32_t(uint64_t(a[n]) >> 32));
        } else if (type[0] == '[') {   // and where in it: the next argument
            const jobject array = jobject(a[n]);
            const size_t skip = n + 1 < a.size() ? size_t(uint32_t(a[++n])) : 0;
            at = std::min(at + 1, end);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const JObject* o = j.get(array);
            if (!o) { words.push_back(0); continue; }
            const size_t each = type[1] == 'B' || type[1] == 'Z' ? 1 : type[1] == 'S' || type[1] == 'C' ? 2 : type[1] == 'J' ? 8 : 4;
            const auto given = std::find_if(lent.begin(), lent.end(), [&](const auto& l) { return l->array == array; });   // one array for two answers
            if (given != lent.end()) { words.push_back((*given)->at.addr + uint32_t(std::min(skip * each, (*given)->bytes))); continue; }
            auto one = std::make_unique<Lent>(x.proc, array, o->data.size());
            if (one->bytes) std::memcpy(x.mem.host(one->at.addr), o->data.data(), one->bytes);
            words.push_back(one->at.addr + uint32_t(std::min(skip * each, one->bytes)));
            lent.push_back(std::move(one));
        } else if (type == "Ljava/lang/String;") {
            const std::string text = a[n] ? j.string(jobject(a[n])) : "";
            auto one = std::make_unique<Lent>(x.proc, 0, text.size());
            std::memcpy(x.mem.host(one->at.addr), text.c_str(), text.size() + 1);
            words.push_back(one->at.addr);
            lent.push_back(std::move(one));
        } else if (type[0] == 'L') {
            buffers.push_back(resolveBuffer(j, x, jobject(a[n]), true));
            words.push_back(buffers.back().addr);
        } else {
            words.push_back(uint32_t(a[n]));
        }
    }
    if (bounded && !words.empty()) words.pop_back();
    if (name == "glBindFramebuffer" && words.size() == 2 && !words[1] && currentSurface()) words[1] = currentSurface()->fbo;
    const bool gives = sig.ends_with(")Ljava/lang/String;") && !name.starts_with("glGetString");   // a name that C writes where it is told
    const bool mapped = name == "glGetBufferPointerv";
    GuestScratch room(x.proc, 272);
    if (gives) words.insert(words.begin() + std::min<size_t>(words.size(), 2), {256u, room.addr}), words.push_back(room.addr + 8);
    if (mapped) words.push_back(room.addr);
    const auto own = x.proc.lookupSymbol("android:" + name);
    uint32_t result = uint32_t(x.proc.callGuest(x.cpu, own ? *own : glFn(x.proc, name.c_str()), words));
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    for (const auto& one : lent)
        if (JObject* o = one->array ? j.get(one->array) : nullptr; o && o->data.size() == one->bytes && one->bytes) std::memcpy(o->data.data(), x.mem.host(one->at.addr), one->bytes);
    for (const auto& one : buffers)
        if (JObject* o = one.scratch && one.backingArray ? j.get(one.backingArray) : nullptr; o && o->data.size() == one.bytes && one.bytes) std::memcpy(o->data.data(), x.mem.host(one.addr), one.bytes);
    if (gives) result = room.addr + 8;
    if (sig.ends_with(")Ljava/nio/Buffer;")) {
        uint32_t size = words.size() > 2 ? words[2] : 0;
        if (mapped) {
            result = x.mem.read<uint32_t>(room.addr);
            x.mem.write<uint32_t>(room.addr, 0);
            glCall(x, "glGetBufferParameteriv", {words[0], 0x9120, room.addr});   // GL_BUFFER_MAP_LENGTH
            size = x.mem.read<uint32_t>(room.addr);
        }
        if (!result) return JValue(0);
        const jobject made = j.newObject("java/nio/DirectByteBuffer");
        if (JObject* o = j.get(made)) { o->fields["hvm.address"] = result; o->fields["hvm.capacity"] = size; }
        return JValue(made);
    }
    if (sig.ends_with("Ljava/lang/String;")) return JValue(result ? j.newString(x.proc.readCString(result, 65536)) : 0);
    return JValue(result);
}
// EGL for them: com.google.android.gles_jni.EGLImpl has the objects and gives the numbers here (changes.patch).
void registerSystemEgl(Jni& j) {
    const std::string cls = "com/google/android/gles_jni/EGLImpl";
    j.method(cls, "call", "(Ljava/lang/String;[I[I[I[I)I", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const std::string name = j.string(jobject(a[0]));
        std::vector<uint32_t> words;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const JObject* o = j.get(jobject(a[1]));
            words.resize(o ? o->data.size() / 4 : 0);
            if (!words.empty()) std::memcpy(words.data(), o->data.data(), words.size() * 4);
        }
        Ints lists[] = {Ints(j, x, jobject(a[2]), 0), Ints(j, x, jobject(a[3]), 0), Ints(j, x, jobject(a[4]), 0)};
        for (uint32_t& word : words)
            if (word >= 0x7fff0001 && word <= 0x7fff0003) word = lists[word - 0x7fff0001].address();
        const JValue result = eglCall(x, name.c_str(), words);
        for (auto& one : lists) one.back();
        return result;
    });
    j.method(cls, "text", "(II)Ljava/lang/String;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const uint32_t text = eglCall(x, "eglQueryString", {uint32_t(a[0]), uint32_t(a[1])});
        return JValue(text ? j.newString(x.proc.readCString(text)) : 0);
    });
    j.method(cls, "window", "(Landroid/view/Surface;)I", [](Jni&, Ctx& x, jobject, const auto& a) { return JValue(eglCall(x, "ANativeWindow_fromSurface", {0, uint32_t(a[0])})); });
}

void registerJavaGles(Jni& j) {
    registerSystemEgl(j);
    registerGlUtils(j);
    // android.opengl.GLSurfaceView
    const std::string kGsv = "android/opengl/GLSurfaceView";
    j.method(kGsv, "<init>", "(Landroid/content/Context;)V", [](Jni& j, Ctx& x, jobject self, const auto&) {
        auto& st = x.proc.service<GlViewState>();
        std::lock_guard<std::mutex> lk(st.mu);
        st.view = self;
        if (JObject* o = j.get(self)) o->permanent = true;
        return JValue(0);
    });
    j.method(kGsv, "setRenderer", "(Landroid/opengl/GLSurfaceView$Renderer;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto& st = x.proc.service<GlViewState>();
        std::lock_guard<std::mutex> lk(st.mu);
        st.view = self;
        st.renderer = jobject(a[0]);
        if (JObject* o = j.get(st.renderer)) o->permanent = true;
        return JValue(0);
    });
    j.method(kGsv, "queueEvent", "(Ljava/lang/Runnable;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const jobject r = jobject(a[0]);
        if (!r) return JValue(0);
        if (JObject* o = j.get(r)) o->permanent = true;
        auto& st = x.proc.service<GlViewState>();
        std::lock_guard<std::mutex> lk(st.mu);
        st.events.push_back(r);
        return JValue(0);
    });
    j.method(kGsv, "setEGLConfigChooser", "(Landroid/opengl/GLSurfaceView$EGLConfigChooser;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kGsv, "setEGLConfigChooser", "(IIIIII)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    // A game has its own factory to ask for OpenGL ES 2 or later (Godot, libGDX): without one it gets version 1.
    j.method(kGsv, "setEGLContextFactory", "(Landroid/opengl/GLSurfaceView$EGLContextFactory;)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        auto& st = x.proc.service<GlViewState>();
        std::lock_guard<std::mutex> lk(st.mu);
        if (a[0]) st.version = 2;
        return JValue(0);
    });
    j.method(kGsv, "setEGLContextClientVersion", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        auto& st = x.proc.service<GlViewState>();
        std::lock_guard<std::mutex> lk(st.mu);
        st.version = uint32_t(a[0]);
        return JValue(0);
    });
    j.method(kGsv, "setPreserveEGLContextOnPause", "(Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kGsv, "setRenderMode", "(I)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kGsv, "requestRender", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kGsv, "onPause", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kGsv, "onResume", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kGsv, "onDetachedFromWindow", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    registerEgl10(j);

    // javax.microedition.khronos.opengles.GL10
    const std::string kGl10 = "javax/microedition/khronos/opengles/GL10";
    j.method(kGl10, "glGetString", "(I)Ljava/lang/String;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const uint32_t ptr = glCall(x, "glGetString", {uint32_t(a[0])});
        return JValue(j.newString(ptr ? x.proc.readCString(ptr, 4096) : ""));
    });
    j.method(kGl10, "glViewport", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glViewport", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])});
        return JValue(0);
    });

    // android.opengl.GLES20 — forwards to HydrogenVM's GLES2 / HostGL functions.
    const std::string kGl = "android/opengl/GLES20";

    j.method(kGl, "glActiveTexture", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glActiveTexture", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glAttachShader", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glAttachShader", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glBindAttribLocation", "(IILjava/lang/String;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const std::string name = j.string(jobject(a[2]));
        GuestScratch s(x.proc, uint32_t(name.size() + 1));
        std::memcpy(x.mem.host(s.addr), name.c_str(), name.size() + 1);
        glCall(x, "glBindAttribLocation", {uint32_t(a[0]), uint32_t(a[1]), s.addr});
        return JValue(0);
    });
    j.method(kGl, "glBindBuffer", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glBindBuffer", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glBindFramebuffer", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        uint32_t fb = uint32_t(a[1]);
        if (fb == 0 && currentSurface() && currentSurface()->fbo) fb = currentSurface()->fbo;
        glCall(x, "glBindFramebuffer", {uint32_t(a[0]), fb});
        return JValue(0);
    });
    j.method(kGl, "glBindRenderbuffer", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glBindRenderbuffer", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glBindTexture", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glBindTexture", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glBlendColor", "(FFFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glBlendColor", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glBlendEquation", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glBlendEquation", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glBlendEquationSeparate", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glBlendEquationSeparate", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glBlendFunc", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glBlendFunc", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glBlendFuncSeparate", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glBlendFuncSeparate", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glBufferData", "(IILjava/nio/Buffer;I)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[2]), true);
        glCall(x, "glBufferData", {uint32_t(a[0]), uint32_t(a[1]), buf.addr, uint32_t(a[3])});
        return JValue(0);
    });
    j.method(kGl, "glBufferSubData", "(IIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[3]), true);
        glCall(x, "glBufferSubData", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), buf.addr});
        return JValue(0);
    });
    j.method(kGl, "glCheckFramebufferStatus", "(I)I", [](Jni&, Ctx& x, jobject, const auto& a) {
        return JValue(glCall(x, "glCheckFramebufferStatus", {uint32_t(a[0])}));
    });
    j.method(kGl, "glClear", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glClear", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glClearColor", "(FFFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glClearColor", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glClearDepthf", "(F)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glClearDepthf", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glClearStencil", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glClearStencil", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glColorMask", "(ZZZZ)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glColorMask", {uint32_t(a[0]) & 1, uint32_t(a[1]) & 1, uint32_t(a[2]) & 1, uint32_t(a[3]) & 1}); return JValue(0);
    });
    j.method(kGl, "glCompileShader", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glCompileShader", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glCompressedTexImage2D", "(IIIIIIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[7]), true);
        glCall(x, "glCompressedTexImage2D", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3]),
                                             uint32_t(a[4]), uint32_t(a[5]), uint32_t(a[6]), buf.addr});
        return JValue(0);
    });
    j.method(kGl, "glCreateProgram", "()I", [](Jni&, Ctx& x, jobject, const auto&) {
        return JValue(glCall(x, "glCreateProgram", {}));
    });
    j.method(kGl, "glCreateShader", "(I)I", [](Jni&, Ctx& x, jobject, const auto& a) {
        return JValue(glCall(x, "glCreateShader", {uint32_t(a[0])}));
    });
    j.method(kGl, "glCullFace", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glCullFace", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glDeleteBuffers", "(I[II)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        glIntArrayIn(j, x, "glDeleteBuffers", int32_t(a[0]), jobject(a[1]), int32_t(a[2])); return JValue(0);
    });
    j.method(kGl, "glDeleteFramebuffers", "(I[II)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        glIntArrayIn(j, x, "glDeleteFramebuffers", int32_t(a[0]), jobject(a[1]), int32_t(a[2])); return JValue(0);
    });
    j.method(kGl, "glDeleteProgram", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glDeleteProgram", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glDeleteRenderbuffers", "(I[II)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        glIntArrayIn(j, x, "glDeleteRenderbuffers", int32_t(a[0]), jobject(a[1]), int32_t(a[2])); return JValue(0);
    });
    j.method(kGl, "glDeleteShader", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glDeleteShader", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glDeleteTextures", "(I[II)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        glIntArrayIn(j, x, "glDeleteTextures", int32_t(a[0]), jobject(a[1]), int32_t(a[2])); return JValue(0);
    });
    j.method(kGl, "glDepthFunc", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glDepthFunc", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glDepthMask", "(Z)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glDepthMask", {uint32_t(a[0]) & 1}); return JValue(0);
    });
    j.method(kGl, "glDisable", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glDisable", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glDisableVertexAttribArray", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glDisableVertexAttribArray", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glDrawArrays", "(III)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glDrawArrays", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
    });
    j.method(kGl, "glDrawElements", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glDrawElements", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glDrawElements", "(IIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[3]), true);
        glCall(x, "glDrawElements", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), buf.addr});
        return JValue(0);
    });
    j.method(kGl, "glEnable", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glEnable", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glEnableVertexAttribArray", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glEnableVertexAttribArray", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glFinish", "()V", [](Jni&, Ctx& x, jobject, const auto&) {
        glCall(x, "glFinish", {}); return JValue(0);
    });
    j.method(kGl, "glFlush", "()V", [](Jni&, Ctx& x, jobject, const auto&) {
        glCall(x, "glFlush", {}); return JValue(0);
    });
    j.method(kGl, "glFramebufferRenderbuffer", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glFramebufferRenderbuffer", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glFramebufferTexture2D", "(IIIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glFramebufferTexture2D", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3]), uint32_t(a[4])}); return JValue(0);
    });
    j.method(kGl, "glFrontFace", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glFrontFace", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glGenBuffers", "(I[II)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        glIntArrayOut(j, x, "glGenBuffers", int32_t(a[0]), jobject(a[1]), int32_t(a[2])); return JValue(0);
    });
    j.method(kGl, "glGenFramebuffers", "(I[II)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        glIntArrayOut(j, x, "glGenFramebuffers", int32_t(a[0]), jobject(a[1]), int32_t(a[2])); return JValue(0);
    });
    j.method(kGl, "glGenRenderbuffers", "(I[II)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        glIntArrayOut(j, x, "glGenRenderbuffers", int32_t(a[0]), jobject(a[1]), int32_t(a[2])); return JValue(0);
    });
    j.method(kGl, "glGenTextures", "(I[II)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        glIntArrayOut(j, x, "glGenTextures", int32_t(a[0]), jobject(a[1]), int32_t(a[2])); return JValue(0);
    });
    j.method(kGl, "glGenerateMipmap", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glGenerateMipmap", {uint32_t(a[0])}); return JValue(0);
    });
    auto getActive = [](Jni& j, Ctx& x, const char* fn, const std::vector<JValue>& a) {
        const uint32_t prog = uint32_t(a[0]), idx = uint32_t(a[1]);
        const int32_t bufsize = std::max<int32_t>(1, int32_t(a[2]));
        GuestScratch s(x.proc, uint32_t(16 + bufsize));
        glCall(x, fn, {prog, idx, uint32_t(bufsize), s.addr, s.addr + 4, s.addr + 8, s.addr + 16});
        const int32_t len = x.mem.read<int32_t>(s.addr);
        const int32_t size = x.mem.read<int32_t>(s.addr + 4);
        const int32_t type = x.mem.read<int32_t>(s.addr + 8);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        auto writeInt = [&](jobject arrH, int32_t off, int32_t val) {
            if (JObject* arr = j.get(arrH); arr && off >= 0 && size_t(off) * 4 + 4 <= arr->data.size())
                std::memcpy(arr->data.data() + size_t(off) * 4, &val, 4);
        };
        writeInt(jobject(a[3]), int32_t(a[4]), len);
        writeInt(jobject(a[5]), int32_t(a[6]), size);
        writeInt(jobject(a[7]), int32_t(a[8]), type);
        if (JObject* nameArr = j.get(jobject(a[9]))) {
            const int32_t off = int32_t(a[10]);
            const int32_t copyLen = std::min<int32_t>(bufsize, std::max<int32_t>(0, int32_t(nameArr->data.size()) - off));
            if (off >= 0 && copyLen > 0)
                std::memcpy(nameArr->data.data() + off, x.mem.host(s.addr + 16), size_t(copyLen));
        }
        return JValue(0);
    };
    j.method(kGl, "glGetActiveAttrib", "(III[II[II[II[BI)V", [getActive](Jni& j, Ctx& x, jobject, const auto& a) {
        return getActive(j, x, "glGetActiveAttrib", a);
    });
    j.method(kGl, "glGetActiveUniform", "(III[II[II[II[BI)V", [getActive](Jni& j, Ctx& x, jobject, const auto& a) {
        return getActive(j, x, "glGetActiveUniform", a);
    });
    j.method(kGl, "glGetAttribLocation", "(ILjava/lang/String;)I", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const std::string name = j.string(jobject(a[1]));
        GuestScratch s(x.proc, uint32_t(name.size() + 1));
        std::memcpy(x.mem.host(s.addr), name.c_str(), name.size() + 1);
        return JValue(glCall(x, "glGetAttribLocation", {uint32_t(a[0]), s.addr}));
    });
    j.method(kGl, "glGetError", "()I", [](Jni&, Ctx& x, jobject, const auto&) {
        return JValue(glCall(x, "glGetError", {}));
    });
    j.method(kGl, "glGetFloatv", "(ILjava/nio/FloatBuffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[1]), false);
        if (buf.addr) glCall(x, "glGetFloatv", {uint32_t(a[0]), buf.addr});
        return JValue(0);
    });
    j.method(kGl, "glGetIntegerv", "(ILjava/nio/IntBuffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[1]), false);
        if (buf.addr) {
            glCall(x, "glGetIntegerv", {uint32_t(a[0]), buf.addr});
            if (uint32_t(a[0]) == 0x8CA6 && currentSurface() && currentSurface()->fbo &&
                x.mem.read<uint32_t>(buf.addr) == currentSurface()->fbo)
                x.mem.write<uint32_t>(buf.addr, 0);
        }
        return JValue(0);
    });
    // The same into an array: how many numbers a question answers is the driver's to know, so it fills a
    // copy of the array, with room to spare.
    for (const auto& [name, sig, keys] : {std::tuple("glGetIntegerv", "(I[II)V", 1), std::tuple("glGetFloatv", "(I[FI)V", 1), std::tuple("glGetBooleanv", "(I[ZI)V", 1),
                                          std::tuple("glGetProgramiv", "(II[II)V", 2), std::tuple("glGetShaderiv", "(II[II)V", 2), std::tuple("glGetTexParameteriv", "(II[II)V", 2),
                                          std::tuple("glGetRenderbufferParameteriv", "(II[II)V", 2), std::tuple("glGetBufferParameteriv", "(II[II)V", 2)})
        j.method(kGl, name, sig, [name = name, keys = keys](Jni& j, Ctx& x, jobject, const auto& a) {
            constexpr size_t kRoom = 4096;
            GuestScratch out(x.proc, uint32_t(kRoom));
            auto* mine = static_cast<uint8_t*>(x.mem.host(out.addr));
            const auto span = [&](JObject* array) -> std::pair<uint8_t*, size_t> {
                const size_t from = size_t(uint32_t(a[size_t(keys) + 1])) * (array && array->elem == 'Z' ? 1 : 4);
                return array && from < array->data.size() ? std::pair(array->data.data() + from, std::min(kRoom, array->data.size() - from)) : std::pair(static_cast<uint8_t*>(nullptr), size_t(0));
            };
            const auto copy = [&](bool back) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                const auto [at, size] = span(j.get(jobject(a[size_t(keys)])));
                if (size) std::memcpy(back ? at : mine, back ? mine : at, size);
                return size;
            };
            if (!copy(false)) throw Dex::JavaException{u"Ljava/lang/IllegalArgumentException;", 0, u"params == null or too short"};
            if (keys == 1) glCall(x, name, {uint32_t(a[0]), out.addr});
            else glCall(x, name, {uint32_t(a[0]), uint32_t(a[1]), out.addr});
            if (uint32_t(a[0]) == 0x8CA6 && keys == 1 && currentSurface() && currentSurface()->fbo && x.mem.read<uint32_t>(out.addr) == currentSurface()->fbo)
                x.mem.write<uint32_t>(out.addr, 0);   // GL_FRAMEBUFFER_BINDING: the screen is 0
            copy(true);
            return JValue(0);
        });
    j.method(kGl, "glGetProgramInfoLog", "(I)Ljava/lang/String;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        GuestScratch s(x.proc, 4100);
        glCall(x, "glGetProgramInfoLog", {uint32_t(a[0]), 4096, s.addr, s.addr + 4});
        return JValue(j.newString(x.proc.readCString(s.addr + 4, 4096)));
    });
    j.method(kGl, "glGetProgramiv", "(IILjava/nio/IntBuffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[2]), false);
        if (buf.addr) glCall(x, "glGetProgramiv", {uint32_t(a[0]), uint32_t(a[1]), buf.addr});
        return JValue(0);
    });
    j.method(kGl, "glGetShaderInfoLog", "(I)Ljava/lang/String;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        GuestScratch s(x.proc, 4100);
        glCall(x, "glGetShaderInfoLog", {uint32_t(a[0]), 4096, s.addr, s.addr + 4});
        return JValue(j.newString(x.proc.readCString(s.addr + 4, 4096)));
    });
    j.method(kGl, "glGetShaderiv", "(IILjava/nio/IntBuffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[2]), false);
        if (buf.addr) glCall(x, "glGetShaderiv", {uint32_t(a[0]), uint32_t(a[1]), buf.addr});
        return JValue(0);
    });
    j.method(kGl, "glGetString", "(I)Ljava/lang/String;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const uint32_t ptr = glCall(x, "glGetString", {uint32_t(a[0])});
        return JValue(j.newString(ptr ? x.proc.readCString(ptr, 4096) : ""));
    });
    j.method(kGl, "glGetUniformLocation", "(ILjava/lang/String;)I", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const std::string name = j.string(jobject(a[1]));
        GuestScratch s(x.proc, uint32_t(name.size() + 1));
        std::memcpy(x.mem.host(s.addr), name.c_str(), name.size() + 1);
        return JValue(glCall(x, "glGetUniformLocation", {uint32_t(a[0]), s.addr}));
    });
    j.method(kGl, "glLinkProgram", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glLinkProgram", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glPixelStorei", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glPixelStorei", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glRenderbufferStorage", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glRenderbufferStorage", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glScissor", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glScissor", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glShaderSource", "(ILjava/lang/String;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const std::string src = j.string(jobject(a[1]));
        GuestScratch s(x.proc, uint32_t(8 + src.size() + 1));
        const uint32_t strAddr = s.addr + 8;
        std::memcpy(x.mem.host(strAddr), src.c_str(), src.size() + 1);
        x.mem.write<uint32_t>(s.addr, strAddr);
        x.mem.write<int32_t>(s.addr + 4, int32_t(src.size()));
        glCall(x, "glShaderSource", {uint32_t(a[0]), 1, s.addr, s.addr + 4});
        return JValue(0);
    });
    j.method(kGl, "glTexImage2D", "(IIIIIIIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[8]), true);
        glCall(x, "glTexImage2D", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3]),
                                   uint32_t(a[4]), uint32_t(a[5]), uint32_t(a[6]), uint32_t(a[7]), buf.addr});
        return JValue(0);
    });
    j.method(kGl, "glTexParameterf", "(IIF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glTexParameterf", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
    });
    j.method(kGl, "glTexParameteri", "(III)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glTexParameteri", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
    });
    j.method(kGl, "glTexSubImage2D", "(IIIIIIIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[8]), true);
        glCall(x, "glTexSubImage2D", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3]),
                                      uint32_t(a[4]), uint32_t(a[5]), uint32_t(a[6]), uint32_t(a[7]), buf.addr});
        return JValue(0);
    });
    j.method(kGl, "glUniform1f", "(IF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glUniform1f", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glUniform1i", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glUniform1i", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glUniform2f", "(IFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glUniform2f", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
    });
    j.method(kGl, "glUniform3f", "(IFFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glUniform3f", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glUniform4f", "(IFFFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glUniform4f", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3]), uint32_t(a[4])}); return JValue(0);
    });
    auto uniformArr = [&](const char* glName, const char* sig, int comps) {
        j.method(kGl, glName, sig, [glName, comps](Jni& j, Ctx& x, jobject, const auto& a) {
            const int32_t count = int32_t(a[1]), off = int32_t(a[3]);
            if (count <= 0 || off < 0) return JValue(0);
            const size_t bytes = size_t(count) * size_t(comps) * 4;
            GuestScratch s(x.proc, uint32_t(bytes));
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* arr = j.get(jobject(a[2])); arr && size_t(off) * 4 + bytes <= arr->data.size())
                    std::memcpy(x.mem.host(s.addr), arr->data.data() + size_t(off) * 4, bytes);
            }
            glCall(x, glName, {uint32_t(a[0]), uint32_t(count), s.addr});
            return JValue(0);
        });
    };
    auto uniformBuf = [&](const char* glName, const char* sig) {
        j.method(kGl, glName, sig, [glName](Jni& j, Ctx& x, jobject, const auto& a) {
            const auto buf = resolveBuffer(j, x, jobject(a[2]), true);
            glCall(x, glName, {uint32_t(a[0]), uint32_t(a[1]), buf.addr});
            return JValue(0);
        });
    };
    uniformArr("glUniform1fv", "(II[FI)V", 1); uniformBuf("glUniform1fv", "(IILjava/nio/FloatBuffer;)V");
    uniformArr("glUniform2fv", "(II[FI)V", 2); uniformBuf("glUniform2fv", "(IILjava/nio/FloatBuffer;)V");
    uniformArr("glUniform3fv", "(II[FI)V", 3); uniformBuf("glUniform3fv", "(IILjava/nio/FloatBuffer;)V");
    uniformArr("glUniform4fv", "(II[FI)V", 4); uniformBuf("glUniform4fv", "(IILjava/nio/FloatBuffer;)V");
    uniformArr("glUniform1iv", "(II[II)V", 1); uniformBuf("glUniform1iv", "(IILjava/nio/IntBuffer;)V");
    uniformArr("glUniform2iv", "(II[II)V", 2); uniformBuf("glUniform2iv", "(IILjava/nio/IntBuffer;)V");
    uniformArr("glUniform3iv", "(II[II)V", 3); uniformBuf("glUniform3iv", "(IILjava/nio/IntBuffer;)V");
    uniformArr("glUniform4iv", "(II[II)V", 4); uniformBuf("glUniform4iv", "(IILjava/nio/IntBuffer;)V");
    j.method(kGl, "glUniform2i", "(III)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glUniform2i", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
    });
    j.method(kGl, "glUniform3i", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glUniform3i", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glUniform4i", "(IIIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glUniform4i", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3]), uint32_t(a[4])}); return JValue(0);
    });
    auto uniformMatArr = [&](const char* glName, int comps) {
        j.method(kGl, glName, "(IIZ[FI)V", [glName, comps](Jni& j, Ctx& x, jobject, const auto& a) {
            const int32_t count = int32_t(a[1]), off = int32_t(a[4]);
            if (count <= 0 || off < 0) return JValue(0);
            const size_t bytes = size_t(count) * size_t(comps) * 4;
            GuestScratch s(x.proc, uint32_t(bytes));
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* arr = j.get(jobject(a[3])); arr && size_t(off) * 4 + bytes <= arr->data.size())
                    std::memcpy(x.mem.host(s.addr), arr->data.data() + size_t(off) * 4, bytes);
            }
            glCall(x, glName, {uint32_t(a[0]), uint32_t(count), uint32_t(a[2]) & 1, s.addr});
            return JValue(0);
        });
        j.method(kGl, glName, "(IIZLjava/nio/FloatBuffer;)V", [glName](Jni& j, Ctx& x, jobject, const auto& a) {
            const auto buf = resolveBuffer(j, x, jobject(a[3]), true);
            glCall(x, glName, {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]) & 1, buf.addr});
            return JValue(0);
        });
    };
    uniformMatArr("glUniformMatrix2fv", 4);
    uniformMatArr("glUniformMatrix3fv", 9);
    uniformMatArr("glUniformMatrix4fv", 16);
    j.method(kGl, "glUseProgram", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glUseProgram", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glVertexAttribPointer", "(IIIZII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glVertexAttribPointer", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]),
                                            uint32_t(a[3]) & 1, uint32_t(a[4]), uint32_t(a[5])});
        return JValue(0);
    });
    j.method(kGl, "glVertexAttribPointer", "(IIIZILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const auto buf = resolveBuffer(j, x, jobject(a[5]), true);
        glCall(x, "glVertexAttribPointer", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]),
                                            uint32_t(a[3]) & 1, uint32_t(a[4]), buf.addr});
        return JValue(0);
    });
    j.method(kGl, "glViewport", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glViewport", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glStencilMask", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glStencilMask", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glStencilMaskSeparate", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glStencilMaskSeparate", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glStencilFunc", "(III)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glStencilFunc", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
    });
    j.method(kGl, "glStencilFuncSeparate", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glStencilFuncSeparate", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glStencilOp", "(III)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glStencilOp", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
    });
    j.method(kGl, "glStencilOpSeparate", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glStencilOpSeparate", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
    });
    j.method(kGl, "glClearStencil", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glClearStencil", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glClearDepthf", "(F)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glClearDepthf", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glDepthRangef", "(FF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glDepthRangef", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glPolygonOffset", "(FF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glPolygonOffset", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glSampleCoverage", "(FZ)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glSampleCoverage", {uint32_t(a[0]), uint32_t(a[1]) & 1}); return JValue(0);
    });
    j.method(kGl, "glLineWidth", "(F)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glLineWidth", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glFrontFace", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glFrontFace", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glCullFace", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glCullFace", {uint32_t(a[0])}); return JValue(0);
    });
    j.method(kGl, "glHint", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
        glCall(x, "glHint", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
    });
    j.method(kGl, "glFlush", "()V", [](Jni&, Ctx& x, jobject, const auto&) {
        glCall(x, "glFlush", {}); return JValue(0);
    });
    j.method(kGl, "glFinish", "()V", [](Jni&, Ctx& x, jobject, const auto&) {
        glCall(x, "glFinish", {}); return JValue(0);
    });
    j.method(kGl, "glReadPixels", "(IIIIIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        auto buf = resolveBuffer(j, x, jobject(a[6]), false);
        glCall(x, "glReadPixels", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3]),
                                   uint32_t(a[4]), uint32_t(a[5]), buf.addr});
        if (!buf.direct && buf.backingArray && buf.bytes) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* arr = j.get(buf.backingArray); arr && buf.byteOffset + buf.bytes <= arr->data.size())
                std::memcpy(arr->data.data() + buf.byteOffset, x.mem.host(buf.addr), buf.bytes);
        }
        return JValue(0);
    });

    // javax.microedition.khronos.opengles.GL10 / GL11 (fixed-function OpenGL ES 1.1 Java binding)
    for (const char* kGl10 : {"javax/microedition/khronos/opengles/GL10", "javax/microedition/khronos/opengles/GL11"}) {
        j.method(kGl10, "glClearColor", "(FFFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glClearColor", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
        });
        j.method(kGl10, "glClear", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glClear", {uint32_t(a[0])}); return JValue(0);
        });
        j.method(kGl10, "glViewport", "(IIII)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glViewport", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
        });
        j.method(kGl10, "glMatrixMode", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glMatrixMode", {uint32_t(a[0])}); return JValue(0);
        });
        j.method(kGl10, "glLoadIdentity", "()V", [](Jni&, Ctx& x, jobject, const auto&) {
            glCall(x, "glLoadIdentity", {}); return JValue(0);
        });
        j.method(kGl10, "glPushMatrix", "()V", [](Jni&, Ctx& x, jobject, const auto&) {
            glCall(x, "glPushMatrix", {}); return JValue(0);
        });
        j.method(kGl10, "glPopMatrix", "()V", [](Jni&, Ctx& x, jobject, const auto&) {
            glCall(x, "glPopMatrix", {}); return JValue(0);
        });
        j.method(kGl10, "glOrthof", "(FFFFFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glOrthof", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]),
                                   uint32_t(a[3]), uint32_t(a[4]), uint32_t(a[5])});
            return JValue(0);
        });
        j.method(kGl10, "glFrustumf", "(FFFFFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glFrustumf", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]),
                                     uint32_t(a[3]), uint32_t(a[4]), uint32_t(a[5])});
            return JValue(0);
        });
        j.method(kGl10, "glTranslatef", "(FFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glTranslatef", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
        });
        j.method(kGl10, "glScalef", "(FFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glScalef", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
        });
        j.method(kGl10, "glRotatef", "(FFFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glRotatef", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
        });
        j.method(kGl10, "glEnable", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glEnable", {uint32_t(a[0])}); return JValue(0);
        });
        j.method(kGl10, "glDisable", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glDisable", {uint32_t(a[0])}); return JValue(0);
        });
        j.method(kGl10, "glEnableClientState", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glEnableClientState", {uint32_t(a[0])}); return JValue(0);
        });
        j.method(kGl10, "glDisableClientState", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glDisableClientState", {uint32_t(a[0])}); return JValue(0);
        });
        j.method(kGl10, "glBlendFunc", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glBlendFunc", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
        });
        j.method(kGl10, "glColor4f", "(FFFF)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glColor4f", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3])}); return JValue(0);
        });
        j.method(kGl10, "glLineWidth", "(F)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glLineWidth", {uint32_t(a[0])}); return JValue(0);
        });
        j.method(kGl10, "glPointSize", "(F)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glPointSize", {uint32_t(a[0])}); return JValue(0);
        });
        j.method(kGl10, "glShadeModel", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glShadeModel", {uint32_t(a[0])}); return JValue(0);
        });
        j.method(kGl10, "glHint", "(II)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glHint", {uint32_t(a[0]), uint32_t(a[1])}); return JValue(0);
        });
        j.method(kGl10, "glVertexPointer", "(IIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
            auto buf = resolveBuffer(j, x, jobject(a[3]), true);
            const uint32_t addr = buf.addr;
            if (buf.scratch) {
                auto& st = x.proc.service<GlViewState>();
                std::lock_guard<std::mutex> lk(st.mu);
                st.vtxScratch = std::move(buf.scratch);
            }
            glCall(x, "glVertexPointer", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), addr});
            return JValue(0);
        });
        j.method(kGl10, "glColorPointer", "(IIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
            auto buf = resolveBuffer(j, x, jobject(a[3]), true);
            const uint32_t addr = buf.addr;
            if (buf.scratch) {
                auto& st = x.proc.service<GlViewState>();
                std::lock_guard<std::mutex> lk(st.mu);
                st.colScratch = std::move(buf.scratch);
            }
            glCall(x, "glColorPointer", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), addr});
            return JValue(0);
        });
        j.method(kGl10, "glTexCoordPointer", "(IIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
            auto buf = resolveBuffer(j, x, jobject(a[3]), true);
            const uint32_t addr = buf.addr;
            if (buf.scratch) {
                auto& st = x.proc.service<GlViewState>();
                std::lock_guard<std::mutex> lk(st.mu);
                st.texScratch = std::move(buf.scratch);
            }
            glCall(x, "glTexCoordPointer", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), addr});
            return JValue(0);
        });
        j.method(kGl10, "glDrawArrays", "(III)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            glCall(x, "glDrawArrays", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2])}); return JValue(0);
        });
        j.method(kGl10, "glDrawElements", "(IIILjava/nio/Buffer;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
            const auto buf = resolveBuffer(j, x, jobject(a[3]), true);
            glCall(x, "glDrawElements", {uint32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]), buf.addr});
            return JValue(0);
        });
        j.method(kGl10, "glFlush", "()V", [](Jni&, Ctx& x, jobject, const auto&) {
            glCall(x, "glFlush", {}); return JValue(0);
        });
        j.method(kGl10, "glFinish", "()V", [](Jni&, Ctx& x, jobject, const auto&) {
            glCall(x, "glFinish", {}); return JValue(0);
        });
        j.method(kGl10, "glGetError", "()I", [](Jni&, Ctx& x, jobject, const auto&) {
            return JValue(glCall(x, "glGetError", {}));
        });
    }
    // android.opengl.ETC1 takes native buffers only.
    const auto etc1 = [](Jni& j, Ctx& x, const auto& a, int width, int height, uint32_t size, uint32_t stride) {
        const auto in = resolveBuffer(j, x, jobject(a[0]), false), out = resolveBuffer(j, x, jobject(a[1]), false);
        const auto wrong = [](const char16_t* why) { return Dex::JavaException{u"Ljava/lang/IllegalArgumentException;", 0, why}; };
        if (!in.direct || !out.direct) throw wrong(u"Must use a native order direct Buffer");
        if (width <= 0 || height <= 0 || width > 8192 || height > 8192 || (size != 2 && size != 3) || stride < uint32_t(width) * size) throw wrong(u"width, height, pixelSize or stride");
        if (in.bytes < etc1Size(width, height) || out.bytes < uint64_t(stride) * uint32_t(height)) throw wrong(u"remaining() < needed");
        const auto rgb = decodeEtc1(x.mem.host(in.addr), width, height);
        for (int y = 0; y < height; ++y) {
            uint8_t* to = x.mem.host(out.addr + uint32_t(y) * stride);
            const uint8_t* from = rgb.data() + size_t(y) * size_t(width) * 3;
            if (size == 3) std::memcpy(to, from, size_t(width) * 3);
            else for (int n = 0; n < width; ++n, from += 3, to += 2) {
                const auto packed = uint16_t((from[0] >> 3) << 11 | (from[1] >> 2) << 5 | from[2] >> 3);
                std::memcpy(to, &packed, 2);
            }
        }
        return JValue(0);
    };
    j.method("android/opengl/ETC1", "decodeBlock", "(Ljava/nio/Buffer;Ljava/nio/Buffer;)V", [etc1](Jni& j, Ctx& x, jobject, const auto& a) { return etc1(j, x, a, 4, 4, 3, 12); });
    j.method("android/opengl/ETC1", "decodeImage", "(Ljava/nio/Buffer;Ljava/nio/Buffer;IIII)V", [etc1](Jni& j, Ctx& x, jobject, const auto& a) {
        return etc1(j, x, a, int32_t(a[2]), int32_t(a[3]), uint32_t(a[4]), uint32_t(a[5]));
    });
    // The native half of android.opengl.Matrix: 4 x 4, a column after the other. The result may be one of the two.
    for (const int columns : {4, 1})
        j.method("android/opengl/Matrix", columns == 4 ? "multiplyMM" : "multiplyMV", "([FI[FI[FI)V", [columns](Jni& j, Ctx&, jobject, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const auto at = [&](size_t n, size_t count) -> uint8_t* {
                JObject* o = j.get(jobject(a[n]));
                const size_t from = size_t(uint32_t(a[n + 1])) * 4;
                if (!o || from + count * 4 > o->data.size()) throw Dex::JavaException{u"Ljava/lang/IllegalArgumentException;", 0, u"length - offset < n"};
                return o->data.data() + from;
            };
            uint8_t* const to = at(0, size_t(columns) * 4);
            float left[16], right[16], out[16];
            std::memcpy(left, at(2, 16), 64);
            std::memcpy(right, at(4, size_t(columns) * 4), size_t(columns) * 16);
            for (int c = 0; c < columns; ++c)
                for (int r = 0; r < 4; ++r)
                    out[c * 4 + r] = left[r] * right[c * 4] + left[4 + r] * right[c * 4 + 1] + left[8 + r] * right[c * 4 + 2] + left[12 + r] * right[c * 4 + 3];
            std::memcpy(to, out, size_t(columns) * 16);
            return JValue(0);
        });
}

} // namespace Hydrogen::Runtime::Android
