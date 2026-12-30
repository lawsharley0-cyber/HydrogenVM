#pragma once
#include "runtime/android/Jni.hpp"

namespace Hydrogen::Runtime::Android {

void registerJavaExtras(Jni& j);
void registerJavaExtrasMore(Jni& j);
// For a game whose own Java code runs: from here on this thread is its main one, and what its code posts to the main
// thread waits for the next drainMainQueue (once a frame) instead of running at once.
void startMainQueue(Process& p);
void drainMainQueue(Jni& j, Ctx& x);

} // namespace Hydrogen::Runtime::Android
