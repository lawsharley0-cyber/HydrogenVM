#pragma once
#include "runtime/android/Jni.hpp"

#include <atomic>
#include <memory>

namespace Hydrogen::Runtime::Android {

// Bytes as an InputStream that the engine gives out: new kBytesStream, then <init>([B)V.
inline constexpr const char* kBytesStream = "libcore/io/BytesStream";
void registerJavaExtras(Jni& j);
void registerJavaExtrasMore(Jni& j);
void registerJavaNotices(Jni& j);
void registerJavaThreads(Jni& j);
void registerTimeZones(Jni& j);
// Which form a number takes in a language ("ru", "pt_BR"): zero, one, two, few, many or other, as NativePluralRules numbers them.
enum class Plural { Zero, One, Two, Few, Many, Other };
Plural pluralOf(std::string_view locale, int32_t n);
void registerBigNumbers(Jni& j);
void registerEngineFiles(Process& p, Jni& j);
jobject newDescriptor(Jni& j, int fd);   // a java.io.FileDescriptor that has it
void registerJavaGenerics(Jni& j);
// What a field's or a method's own generic signature says: a Type, or a Type[] for the parameters.
enum class GenericPart { Field, Returns, Parameters };
jobject genericMember(Jni& j, Process& process, const std::string& signature, GenericPart which);
bool onMainJavaThread(Process& process);    // the one that Android calls "main"
std::shared_ptr<std::atomic<bool>> javaInterruptFlag(Process& process);   // of the thread that asks: Thread.interrupt() sets it
// For a game whose own Java code runs: from here on this thread is its main one, and what its code posts to the main
// thread waits for the next drainMainQueue (once a frame) instead of running at once.
void startMainQueue(Process& p);
void drainMainQueue(Jni& j, Ctx& x);

} // namespace Hydrogen::Runtime::Android
