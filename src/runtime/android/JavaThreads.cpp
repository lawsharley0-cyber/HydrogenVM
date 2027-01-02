// HydrogenVM — java.lang.Thread, ThreadGroup and LockSupport: each thread of a game has its own object, interrupt()
// wakes what sleeps, waits or is parked, and a parked thread rests until somebody unparks it. Android's own locks and
// thread pools (src/runtime/android/boot) stand on these.
#include "runtime/android/Jni.hpp"
#include "runtime/android/JavaExtras.hpp"
#include "runtime/android/dex/GuestScheduler.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include "runtime/android/dex/Machine.hpp"
#include "runtime/GuestClock.hpp"
#include "runtime/Rest.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>

namespace Hydrogen::Runtime::Android {
namespace {

using namespace std::chrono_literals;
constexpr auto kSlice = 20ms;   // a waiting thread looks this often whether the game is being closed
const std::string kThread = "java/lang/Thread", kGroup = "java/lang/ThreadGroup";

struct ThreadState {
    std::mutex mu;
    std::condition_variable cv;    // its end, an interrupt, an unpark
    bool started = false, finished = false, daemon = false, permit = false;
    std::atomic<bool> interrupted{false};
    int32_t priority = 5;
    uint64_t id = 0;
    std::string name;
    jobject runnable = 0, handler = 0;
};
using State = std::shared_ptr<ThreadState>;

[[noreturn]] void raise(const char16_t* type) { throw Dex::JavaException{type}; }

State stateOf(Jni& j, jobject self) {
    static std::atomic<uint64_t> next{1};
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(self);
    if (!o) raise(u"Ljava/lang/NullPointerException;");
    if (auto* known = std::any_cast<State>(&o->host)) return *known;
    auto made = std::make_shared<ThreadState>();
    made->id = next++;
    made->name = "Thread-" + std::to_string(made->id);
    o->host = made;
    o->permanent = true;
    return made;
}

uint32_t& currentSlot(Process& process) {
    static const char key = 0;
    return process.threadSlot(&key);
}
// The object of the thread that runs now.
jobject current(Jni& j, Process& process) {
    uint32_t& known = currentSlot(process);
    if (known) return jobject(known);
    jobject made = 0;
    if (onMainJavaThread(process)) {
        made = singleton(j, kThread);   // Looper.getThread() gives the same one
        stateOf(j, made)->name = "main";
    } else {
        made = j.newObject(kThread);
    }
    stateOf(j, made)->started = true;
    known = uint32_t(made);
    return made;
}
void runWork(Jni& j, Ctx& x, jobject self, const State& state) {
    std::string type;
    jobject runnable;
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) type = o->cls;
        runnable = state->runnable;
    }
    JValue nothing = 0;
    // A kind of Thread of the game's own says itself what it does.
    if (type != kThread && Dex::invokeFromJni(j, x, {type, "run", "()V", false}, self, {}, type, false, nothing)) return;
    if (runnable) j.invoke(x, j.methodId("java/lang/Runnable", "run", "()V", false), runnable, {});
}

void start(Jni& j, Ctx& x, jobject self) {
    const State state = stateOf(j, self);
    {
        std::lock_guard<std::mutex> lk(state->mu);
        if (state->started) raise(u"Ljava/lang/IllegalThreadStateException;");
        state->started = true;
    }
    Process* process = &x.proc;
    const bool runs = Dex::guestScheduler(*process)([process, state, self] {
        auto& j = jni(*process);
        Ctx x{*process, process->currentThread().cpu, process->mem()};
        currentSlot(*process) = self;
        try {
            try {
                runWork(j, x, self, state);
            } catch (const Dex::JavaException& raised) {
                x.proc.logf(LogLevel::Warning, "Java thread \"%s\" ended with %s", state->name.c_str(), std::string(raised.type.begin(), raised.type.end()).c_str());
            }
            // On a phone this ends the game; here only the thread.
            if (const jobject raised = std::exchange(Dex::pendingException(*process), 0)) {
                x.proc.logf(LogLevel::Warning, "Java thread \"%s\" ended with %s", state->name.c_str(), Dex::describeException(j, *process, raised).c_str());
                if (state->handler)
                    j.invoke(x, j.methodId("java/lang/Thread$UncaughtExceptionHandler", "uncaughtException", "(Ljava/lang/Thread;Ljava/lang/Throwable;)V", false), state->handler, {JValue(self), JValue(raised)});
                Dex::pendingException(*process) = 0;
            }
        } catch (const ProcessExit&) {   // the game is being closed
        } catch (const CPU::GuestFault& e) {
            x.proc.logf(LogLevel::Error, "Java thread \"%s\" stopped: %s (reason %u at 0x%08x, 0x%08x)", state->name.c_str(), e.what(), unsigned(e.exit), e.pc, e.info);
        } catch (const std::exception& e) {
            x.proc.logf(LogLevel::Error, "Java thread \"%s\" stopped: %s", state->name.c_str(), e.what());
        }
        currentSlot(*process) = 0;
        std::lock_guard<std::mutex> lk(state->mu);
        state->finished = true;
        state->cv.notify_all();
    });
    if (runs) return;
    std::lock_guard<std::mutex> lk(state->mu);
    state->started = false;
    raise(u"Ljava/lang/OutOfMemoryError;");
}

// Until `ready`, the game's own time `ns` is over (none below 0) or the game is being closed.
template <class Ready> void rest(Process& process, ThreadState& state, int64_t ns, Ready ready) {
    const uint64_t until = ns < 0 ? ~uint64_t(0) : GuestClock::monotonicNs() + uint64_t(ns);
    std::unique_lock<std::mutex> lk(state.mu);
    while (!ready()) {
        if (process.stopping()) throw ProcessExit(0, "stopping");
        const uint64_t now = GuestClock::monotonicNs();
        if (now >= until) return;
        restFor(state.cv, lk, std::chrono::nanoseconds(std::min<uint64_t>(until - now, std::chrono::nanoseconds(kSlice).count())));
    }
}

int64_t nanoseconds(JValue ms, JValue ns = 0) {
    const int64_t a = int64_t(ms), b = int32_t(uint32_t(ns));
    if (a < 0 || b < 0 || b > 999999) raise(u"Ljava/lang/IllegalArgumentException;");
    return std::min<int64_t>(a, int64_t(1) << 40) * 1000000 + b;
}

void sleep(Jni& j, Ctx& x, int64_t ns) {
    const State state = stateOf(j, current(j, x.proc));
    rest(x.proc, *state, ns, [&] { return state->interrupted.load(); });
    if (state->interrupted.exchange(false)) raise(u"Ljava/lang/InterruptedException;");
}

void join(Jni& j, Ctx& x, jobject thread, int64_t ns) {
    const State state = stateOf(j, thread), self = stateOf(j, current(j, x.proc));
    rest(x.proc, *state, ns, [&] { return !state->started || state->finished || self->interrupted; });
    if (self->interrupted.exchange(false)) raise(u"Ljava/lang/InterruptedException;");
}

void park(Jni& j, Ctx& x, int64_t ns) {
    const State state = stateOf(j, current(j, x.proc));
    const auto ready = [&] { return state->permit || state->interrupted; };
    {
        std::lock_guard<std::mutex> lk(state->mu);
        if (ready()) { state->permit = false; return; }
    }
    if (!Dex::runWaitPump(x.proc)) rest(x.proc, *state, ns < 0 ? 100000000 : std::min<int64_t>(ns, 100000000), ready);   // it may return early
    std::lock_guard<std::mutex> lk(state->mu);
    state->permit = false;
}

} // namespace

std::shared_ptr<std::atomic<bool>> javaInterruptFlag(Process& process) {
    auto& j = jni(process);
    const State state = stateOf(j, current(j, process));
    return {state, &state->interrupted};
}

void registerJavaThreads(Jni& j) {
    const auto group = [](Jni& j) { return singleton(j, kGroup); };   // all threads are in the one called "main"
    // Each constructor takes some of these, in this order.
    for (const char* sig : {"()V", "(Ljava/lang/String;)V", "(Ljava/lang/Runnable;)V", "(Ljava/lang/Runnable;Ljava/lang/String;)V", "(Ljava/lang/ThreadGroup;Ljava/lang/String;)V",
                            "(Ljava/lang/ThreadGroup;Ljava/lang/Runnable;)V", "(Ljava/lang/ThreadGroup;Ljava/lang/Runnable;Ljava/lang/String;)V", "(Ljava/lang/ThreadGroup;Ljava/lang/Runnable;Ljava/lang/String;J)V"}) {
        const std::string_view text = sig;
        const int groups = text.find("ThreadGroup") != text.npos, runnables = text.find("Runnable") != text.npos, names = text.find("String") != text.npos;
        j.method(kThread, "<init>", sig, [=](Jni& j, Ctx& x, jobject self, const auto& a) {
            const State state = stateOf(j, self), parent = stateOf(j, current(j, x.proc));
            if (names && !a[size_t(groups + runnables)]) raise(u"Ljava/lang/NullPointerException;");
            const std::string name = names ? j.string(jobject(a[size_t(groups + runnables)])) : std::string();
            std::lock_guard<std::mutex> lk(state->mu);
            if (runnables) state->runnable = jobject(a[size_t(groups)]);
            if (names) state->name = name;
            state->daemon = parent->daemon;
            state->priority = parent->priority;
            return JValue(0);
        });
    }
    j.method(kThread, "start", "()V", [](Jni& j, Ctx& x, jobject self, const auto&) { start(j, x, self); return JValue(0); });
    j.method(kThread, "run", "()V", [](Jni& j, Ctx& x, jobject self, const auto&) {
        if (const jobject runnable = stateOf(j, self)->runnable) j.invoke(x, j.methodId("java/lang/Runnable", "run", "()V", false), runnable, {});
        return JValue(0);
    });
    j.method(kThread, "currentThread", "()Ljava/lang/Thread;", [](Jni& j, Ctx& x, jobject, const auto&) { return JValue(current(j, x.proc)); });
    j.method(kThread, "sleep", "(J)V", [](Jni& j, Ctx& x, jobject, const auto& a) { sleep(j, x, nanoseconds(a[0])); return JValue(0); });
    j.method(kThread, "sleep", "(JI)V", [](Jni& j, Ctx& x, jobject, const auto& a) { sleep(j, x, nanoseconds(a[0], a[1])); return JValue(0); });
    j.method(kThread, "join", "()V", [](Jni& j, Ctx& x, jobject self, const auto&) { join(j, x, self, -1); return JValue(0); });
    j.method(kThread, "join", "(J)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { join(j, x, self, a[0] ? nanoseconds(a[0]) : -1); return JValue(0); });
    j.method(kThread, "join", "(JI)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { const int64_t ns = nanoseconds(a[0], a[1]); join(j, x, self, ns ? ns : -1); return JValue(0); });
    j.method(kThread, "yield", "()V", [](Jni&, Ctx&, jobject, const auto&) { std::this_thread::yield(); return JValue(0); });
    j.method(kThread, "interrupt", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
        const State state = stateOf(j, self);
        std::lock_guard<std::mutex> lk(state->mu);
        state->interrupted = state->started && !state->finished;
        state->cv.notify_all();
        return JValue(0);
    });
    j.method(kThread, "isInterrupted", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(stateOf(j, self)->interrupted.load()); });
    j.method(kThread, "interrupted", "()Z", [](Jni&, Ctx& x, jobject, const auto&) { return JValue(javaInterruptFlag(x.proc)->exchange(false)); });
    j.method(kThread, "isAlive", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
        const State state = stateOf(j, self);
        std::lock_guard<std::mutex> lk(state->mu);
        return JValue(state->started && !state->finished);
    });
    j.method(kThread, "getId", "()J", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(stateOf(j, self)->id); });
    j.method(kThread, "setName", "(Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        if (!a[0]) raise(u"Ljava/lang/NullPointerException;");
        const std::string name = j.string(jobject(a[0]));
        const State state = stateOf(j, self);
        std::lock_guard<std::mutex> lk(state->mu);
        state->name = name;
        return JValue(0);
    });
    const auto nameOf = [](Jni& j, jobject self) {
        const State state = stateOf(j, self);
        std::lock_guard<std::mutex> lk(state->mu);
        return state->name;
    };
    j.method(kThread, "getName", "()Ljava/lang/String;", [nameOf](Jni& j, Ctx&, jobject self, const auto&) { return JValue(j.newString(nameOf(j, self))); });
    j.method(kThread, "toString", "()Ljava/lang/String;", [nameOf](Jni& j, Ctx&, jobject self, const auto&) {
        return JValue(j.newString("Thread[" + nameOf(j, self) + "," + std::to_string(stateOf(j, self)->priority) + ",main]"));
    });
    j.method(kThread, "setDaemon", "(Z)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const State state = stateOf(j, self);
        std::lock_guard<std::mutex> lk(state->mu);
        if (state->started) raise(u"Ljava/lang/IllegalThreadStateException;");
        state->daemon = a[0] & 1;
        return JValue(0);
    });
    j.method(kThread, "isDaemon", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(stateOf(j, self)->daemon); });
    j.method(kThread, "setPriority", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const int32_t priority = int32_t(uint32_t(a[0]));
        if (priority < 1 || priority > 10) raise(u"Ljava/lang/IllegalArgumentException;");
        stateOf(j, self)->priority = priority;   // the phone's own scheduler decides, as on many Android phones
        return JValue(0);
    });
    j.method(kThread, "getPriority", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint32_t(stateOf(j, self)->priority)); });
    j.method(kThread, "checkAccess", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });   // allowed: there is no security manager
    j.method(kThread, "getThreadGroup", "()Ljava/lang/ThreadGroup;", [group](Jni& j, Ctx&, jobject self, const auto&) { return stateOf(j, self)->finished ? JValue(0) : JValue(group(j)); });
    const std::string kHandler = "Ljava/lang/Thread$UncaughtExceptionHandler;";
    j.method(kThread, "setUncaughtExceptionHandler", "(" + kHandler + ")V", [](Jni& j, Ctx&, jobject self, const auto& a) { stateOf(j, self)->handler = jobject(a[0]); return JValue(0); });
    j.method(kThread, "getUncaughtExceptionHandler", "()" + kHandler, [group](Jni& j, Ctx&, jobject self, const auto&) {
        const jobject own = stateOf(j, self)->handler;
        return JValue(own ? own : group(j));
    });

    j.superclasses[kGroup] = "java/lang/Object";
    for (const char* sig : {"(Ljava/lang/String;)V", "(Ljava/lang/ThreadGroup;Ljava/lang/String;)V"})
        j.method(kGroup, "<init>", sig, [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields["hvm.name"] = a.back();
            return JValue(0);
        });
    j.method(kGroup, "getName", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        const JValue name = o ? o->fields["hvm.name"] : 0;
        return name ? name : JValue(j.newString("main"));
    });
    j.method(kGroup, "getParent", "()Ljava/lang/ThreadGroup;", [group](Jni& j, Ctx&, jobject self, const auto&) { return self == group(j) ? JValue(0) : JValue(group(j)); });
    j.method(kGroup, "getMaxPriority", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(10); });
    j.method(kGroup, "checkAccess", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });   // allowed, as above
    j.method(kGroup, "uncaughtException", "(Ljava/lang/Thread;Ljava/lang/Throwable;)V", [nameOf](Jni& j, Ctx& x, jobject, const auto& a) {
        x.proc.logf(LogLevel::Warning, "Java thread \"%s\": %s", nameOf(j, jobject(a[0])).c_str(), Dex::describeException(j, x.proc, jobject(a[1])).c_str());
        return JValue(0);
    });

    const std::string kSupport = "java/util/concurrent/locks/LockSupport";
    j.superclasses[kSupport] = "java/lang/Object";
    j.method(kSupport, "park", "()V", [](Jni& j, Ctx& x, jobject, const auto&) { park(j, x, -1); return JValue(0); });
    j.method(kSupport, "park", "(Ljava/lang/Object;)V", [](Jni& j, Ctx& x, jobject, const auto&) { park(j, x, -1); return JValue(0); });
    const auto parkFor = [](Jni& j, Ctx& x, jobject, const auto& a) {
        if (int64_t(a.back()) > 0) park(j, x, int64_t(a.back()));
        return JValue(0);
    };
    j.method(kSupport, "parkNanos", "(J)V", parkFor);
    j.method(kSupport, "parkNanos", "(Ljava/lang/Object;J)V", parkFor);
    const auto parkUntil = [](Jni& j, Ctx& x, jobject, const auto& a) {
        const int64_t left = int64_t(a.back()) - std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        if (left > 0) park(j, x, std::min<int64_t>(left, 1000) * 1000000);
        return JValue(0);
    };
    j.method(kSupport, "parkUntil", "(J)V", parkUntil);
    j.method(kSupport, "parkUntil", "(Ljava/lang/Object;J)V", parkUntil);
    j.method(kSupport, "unpark", "(Ljava/lang/Thread;)V", [](Jni& j, Ctx&, jobject, const auto& a) {
        if (!a[0]) return JValue(0);
        const State state = stateOf(j, jobject(a[0]));
        std::lock_guard<std::mutex> lk(state->mu);
        state->permit = true;
        state->cv.notify_all();
        return JValue(0);
    });
}

} // namespace Hydrogen::Runtime::Android
