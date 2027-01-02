#pragma once
#include "runtime/android/Jni.hpp"
#include <functional>
#include <mutex>
#include <thread>

namespace Hydrogen::Runtime::Android::Dex {

bool invokeFromJni(Jni& jni, Ctx& context, const Jni::MethodInfo& method, jobject receiver,
                   const std::vector<JValue>& args, const std::string& receiverClass,
                   bool nonvirtual, JValue& result);
// Invoke an interpreted lifecycle method without falling back to JNI stubs.
bool invokeActivity(Jni& jni, Ctx& context, const std::string& type, jobject receiver,
                    const std::string& name, const std::string& signature, const std::vector<JValue>& args);
uint32_t& pendingException(Process& process);
std::string describeException(Jni& jni, Process& process, jobject exception);
bool instantiateFromJni(Jni& jni, Ctx& context, const std::string& cls, const std::string& ctorSig,
                        const std::vector<JValue>& args, jobject& out);
bool readFieldFromJni(Jni& jni, Ctx& context, const std::string& cls, const std::string& fieldName,
                      jobject receiver, JValue& out);
bool writeFieldFromJni(Jni& jni, Ctx& context, const std::string& cls, const std::string& fieldName,
                       jobject receiver, JValue value);
struct Picture;   // Drawing.hpp
std::shared_ptr<Picture> pictureFromJni(Process& process, Jni& jni, jobject bitmap);   // null: none, or a recycled one
std::shared_ptr<Picture> pictureFromJni(Process& process, uint32_t handle);            // by what Bitmap.java keeps of it
jobject bitmapFromJni(Process& process, Jni& jni, std::shared_ptr<Picture> picture);    // a Bitmap to draw on; 0 without DEX code
uint32_t typefaceFromJni(Process& process, std::vector<uint8_t> file);   // what a Typeface keeps of a font; 0 if it isn't one
void registerReflection(Jni& jni);
void registerFormat(Jni& jni);   // String.format, for libraries and the host's own classes
jobject causeOf(Process& process, Jni& jni, jobject exception);   // Throwable.getCause; 0 for none
// Class and method of each place where an exception was made, or where this thread is now (0). The innermost is first.
std::vector<std::pair<std::string, std::string>> stackTrace(Process& process, Jni& jni, jobject throwable);
std::vector<jobject> collectionElementsFromJni(Process& process, Jni& jni, jobject ref);
std::vector<std::pair<jobject, jobject>> mapEntriesFromJni(Process& process, Jni& jni, jobject ref);
jobject makeCollectionFromJni(Process& process, Jni& jni, bool isSet, const std::vector<jobject>& items);
jobject makeMapFromJni(Process& process, Jni& jni, const std::vector<std::pair<jobject, jobject>>& entries);
// toString() of an object whose class is the engine's own and has none there (a string, a number, an array).
jobject plainTextFromJni(Process& process, Jni& j, jobject object);
bool classInfoFromJni(Process& process, const std::string& cls, std::string& superCls, uint32_t& flags);
jobject classFromDescriptor(Process& process, Jni& jni, const std::string& descriptor);   // [I, Ljava/lang/String; ...
bool classAnnotatedFromJni(Process& process, const std::string& cls, const std::string& with);
std::string classGenericSignatureFromJni(Process& process, const std::string& cls);
std::vector<std::string> classInterfacesFromJni(Process& process, const std::string& cls);
bool isAssignableFromJni(Process& process, const std::string& fromCls, const std::string& toCls);

// Work one thread owes to code that waits on it. On Android a game's activity callbacks run on
// the UI thread while GLSurfaceView draws on its own thread; HydrogenVM runs both on the activity
// thread. libGDX's onPause and onDestroy wait for the next onDrawFrame to see their flag
// (AndroidGraphics.pause/destroy), which on one thread never comes. While a lifecycle callback
// runs, the driver arms this with one frame of drawing: an Object.wait on that thread draws the
// frame first and then returns as a spurious wakeup, so the waiting loop sees the flag handled.
struct WaitPump {
    std::mutex mu;
    std::thread::id thread;          // the thread whose waits may draw
    std::function<void()> work;      // one frame; empty when unarmed
    bool running = false;            // no nested draw from a wait inside the frame
    explicit WaitPump(Process&) {}
};
// Called by Object.wait (Machine::Host::waitPump): runs the armed work if this is its thread.
bool runWaitPump(Process& process);

} // namespace Hydrogen::Runtime::Android::Dex
