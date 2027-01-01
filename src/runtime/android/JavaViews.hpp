// The view tree that the host's Java classes share: JavaViews.cpp builds it, JavaLayout.cpp places it and brings touches to it.
#pragma once
#include "runtime/android/Jni.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include <unordered_map>

namespace Hydrogen::Graphics { struct Image; }
namespace Hydrogen::Runtime::Android {
namespace Tree {

struct Views {
    explicit Views(Process&) {}
    std::unordered_map<jobject, std::vector<jobject>> children;   // under Jni's lock
    std::atomic<bool> layout{true}, draw{true};                   // wanted in the next frame
    std::atomic<bool> placing{false};                             // the window is being measured and placed
    bool placedAgain = false;                                     // this was the one more time that asking meanwhile gives
};
Views& views(Jni& j);

JValue get(Jni& j, jobject self, const char* name);
void put(Jni& j, jobject self, const char* name, JValue value, bool object = false);
void keep(Jni& j, jobject self);
std::string classOf(Jni& j, jobject self);
JValue call(Jni& j, Ctx& x, jobject self, const std::string& cls, const char* name, const char* sig, const std::vector<JValue>& args = {});
// A number field of an object that is the host's or, as a Rect of Android's own code, the DEX machine's.
void putNumber(Jni& j, Ctx& x, jobject self, const std::string& cls, const char* name, int32_t value);
jobject newRect(Jni& j, Ctx& x, int32_t left, int32_t top, int32_t right, int32_t bottom);
bool isA(Jni& j, std::string cls, const std::string& of);   // also a game's class over one of Android's
std::vector<jobject> childrenOf(Jni& j, jobject group);
std::pair<int32_t, int32_t> positionInWindow(Jni& j, jobject view);

// A Java method that the host called has thrown: everything up to the Java code (or the frame loop) ends.
struct Thrown {};
inline JValue run(Jni& j, Ctx& x, jobject self, const std::string& cls, const char* name, const char* sig, const std::vector<JValue>& args = {}) {
    const JValue value = call(j, x, self, cls, name, sig, args);
    if (Dex::pendingException(x.proc)) throw Thrown{};
    return value;
}
template <class Work> void method(Jni& j, const std::string& cls, const char* name, const char* sig, Work work) {
    j.method(cls, name, sig, [work](Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) -> JValue {
        try { return work(j, x, self, a); } catch (const Thrown&) { return 0; }
    });
}
inline int32_t number(Jni& j, jobject self, const char* name, int32_t otherwise = 0) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    const JObject* o = j.get(self);
    if (!o) return otherwise;
    const auto at = o->fields.find(name);
    return at == o->fields.end() ? otherwise : int32_t(at->second);
}
inline void setNumber(Jni& j, jobject self, const char* name, int32_t value) { put(j, self, name, uint32_t(value)); }

} // namespace Tree

// The window of the activity that is on the screen, or 0.
jobject currentDecor(Jni& j);
// Once a frame, on the main thread: what is new in the window is told so, measured and placed; surfaces come and go.
void updateViews(Jni& j, Ctx& x, int width, int height);
void dropSurfaces(Jni& j, Ctx& x);   // the activity went to the background
// What a game drew on a surface without OpenGL, for the place of its view in the window (Window.cpp).
struct Place { int x, y, w, h; };
void showSurface(Process& p, jobject view, const Graphics::Image& picture, Place place);
void dropSurface(Process& p, jobject view);
// Where a Java Surface lies in the window, and its view (0: not a view's). False while nobody would see it.
bool surfacePlace(Jni& j, jobject surface, jobject& view, Place& place);
// The window itself, over its surfaces: over the game's own frames if it draws with OpenGL. Null: nothing in it is seen.
void showWindow(Process& p, std::shared_ptr<const Graphics::Image> picture);
bool overGl(Process& p);
void noteGlFrame(Process& p);   // a game drew with OpenGL: what is shown from now on is its frame
// Draws the views of the window (ViewDrawing.cpp). Where surfaces lie it has holes.
void drawViews(Jni& j, Ctx& x, jobject decor, int width, int height);
void setBackground(Jni& j, Ctx& x, jobject view, jobject drawable);   // with the room it asks for
void setLength(Jni& j, jobject view, const char* name, JValue value);  // a float that may be 0
void registerViewDrawing(Jni& j);
// ViewExtras.cpp
void tellOfChild(Jni& j, Ctx& x, jobject group, jobject child, bool added);
void registerViewExtras(Jni& j);
// The pictures beside a TextView's words (left, top, right, bottom) and the room they take on each side.
struct Beside { jobject picture[4] = {}; int32_t w[4] = {}, h[4] = {}, room[4] = {}; bool any = false; };
Beside besideWords(Jni& j, Ctx& x, jobject view);
std::pair<int32_t, int32_t> measureWords(Jni& j, Ctx& x, jobject view, int32_t room);   // a TextView's text. 0: as wide as it likes
// A finger on the window, as an activity gets it. All fingers that are down are in the events.
void touchViews(Jni& j, Ctx& x, jobject activity, TouchPhase phase, float px, float py, uint32_t finger);
void registerJavaLayout(Jni& j);

} // namespace Hydrogen::Runtime::Android
