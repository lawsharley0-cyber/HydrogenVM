// The view tree that the host's Java classes share: JavaViews.cpp builds it, JavaLayout.cpp places it and brings touches to it.
#pragma once
#include "runtime/android/Jni.hpp"
#include <unordered_map>

namespace Hydrogen::Graphics { struct Image; }
namespace Hydrogen::Runtime::Android {
namespace Tree {

struct Views {
    explicit Views(Process&) {}
    std::unordered_map<jobject, std::vector<jobject>> children;   // under Jni's lock
    std::atomic<bool> layout{true}, draw{true};                   // wanted in the next frame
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
// A finger on the window, as an activity gets it. All fingers that are down are in the events.
void touchViews(Jni& j, Ctx& x, jobject activity, TouchPhase phase, float px, float py, uint32_t finger);
void registerJavaLayout(Jni& j);

} // namespace Hydrogen::Runtime::Android
