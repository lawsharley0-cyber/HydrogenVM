#pragma once
#include "runtime/android/Jni.hpp"

#include <atomic>
#include <memory>

namespace Hydrogen::Runtime::Android {

void registerJavaExtras(Jni& j);
void registerJavaExtrasMore(Jni& j);
void registerJavaThreads(Jni& j);
bool onMainJavaThread(Process& process);    // the one that Android calls "main"
std::shared_ptr<std::atomic<bool>> javaInterruptFlag(Process& process);   // of the thread that asks: Thread.interrupt() sets it
// For a game whose own Java code runs: from here on this thread is its main one, and what its code posts to the main
// thread waits for the next drainMainQueue (once a frame) instead of running at once.
void startMainQueue(Process& p);
void drainMainQueue(Jni& j, Ctx& x);

} // namespace Hydrogen::Runtime::Android
