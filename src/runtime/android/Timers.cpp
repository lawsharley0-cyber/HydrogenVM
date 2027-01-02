// HydrogenVM — the timers of bionic's <time.h>: timer_create and the calls around it. As in bionic, each timer that tells
// of itself has a thread, which calls the game's function or raises its signal. All of them go by the game's clock.
#include "runtime/android/Android.hpp"
#include "runtime/android/BionicInternal.hpp"
#include "runtime/GuestClock.hpp"
#include "runtime/Support.hpp"
#include <map>
#include <memory>
#include <mutex>

namespace Hydrogen::Runtime::Android {
namespace {

enum Notify { kSignal = 0, kNone = 1, kThread = 2 };   // SIGEV_*

struct Timer {
    int32_t clock = 0, notify = kSignal, signal = 14;
    uint32_t function = 0, value = 0;
    int64_t due = 0, interval = 0;   // on that clock, in nanoseconds; due 0: not running
    int32_t overrun = 0;
    bool deleted = false;
};
struct Timers {
    explicit Timers(Process&) {}
    std::mutex mu;
    std::map<uint32_t, std::shared_ptr<Timer>> all;
    uint32_t last = 0;
};

int64_t nowOn(int32_t clock) { return clock == 0 ? guestWallNowNs() : GuestClock::monotonicNs(); }

std::shared_ptr<Timer> timerOf(Timers& s, uint32_t id) {
    const auto at = s.all.find(id);
    return at == s.all.end() ? nullptr : at->second;
}
// Moves `due` past `now`, and returns how many times it was reached (0: not yet).
int64_t advance(Timer& t, int64_t now) {
    if (!t.due || t.due > now) return 0;
    const int64_t times = t.interval ? (now - t.due) / t.interval + 1 : 1;
    t.due = t.interval ? t.due + times * t.interval : 0;
    return times;
}

void timerThread(Ctx& x, uint32_t id) {
    if (GuestThread* me = x.proc.currentThreadIfGuest()) me->role.store("a timer of the game's");
    auto& s = x.proc.service<Timers>();
    std::shared_ptr<Timer> timer;
    { std::lock_guard lock(s.mu); timer = timerOf(s, id); }
    while (timer && !x.proc.stopping()) {
        int64_t left = 5'000'000;
        bool tell = false;
        {
            std::lock_guard lock(s.mu);
            if (timer->deleted) return;
            const int64_t now = nowOn(timer->clock);
            if (const int64_t times = advance(*timer, now)) {
                timer->overrun = int32_t(std::min<int64_t>(times - 1, INT32_MAX));
                tell = true;
            } else if (timer->due) left = std::min(left, timer->due - now);
        }
        if (!tell) { GuestClock::nap(GuestClock::now() + std::chrono::nanoseconds(left), std::chrono::milliseconds(5)); continue; }
        if (timer->notify == kThread) x.proc.callGuest(x.cpu, timer->function, {timer->value});
        else sendSignalToTid(x.proc, x.cpu, 1000 + x.proc.mainThread().id, timer->signal);   // for the whole game; Linux prefers its first thread too
    }
}

int32_t t_create(Ctx& x, int32_t clock, GuestPtr event, GuestPtr out) {
    if (clock != 0 && clock != 1 && clock != 7) return linuxFailure(x, 22);
    auto timer = std::make_shared<Timer>();
    timer->clock = clock;
    if (event) {
        timer->value = x.mem.read<uint32_t>(event);
        timer->signal = x.mem.read<int32_t>(event + 4);
        timer->notify = x.mem.read<int32_t>(event + 8);
        timer->function = x.mem.read<uint32_t>(event + 12);
    }
    // SIGEV_THREAD_ID (4), a signal for one thread, is for a C library's own use.
    if (timer->notify < kSignal || timer->notify > kThread || (timer->notify == kThread && !timer->function)
        || (timer->notify == kSignal && (timer->signal < 1 || timer->signal > 32))) return linuxFailure(x, 22);
    auto& s = x.proc.service<Timers>();
    uint32_t id;
    {
        std::lock_guard lock(s.mu);
        id = ++s.last;
        s.all[id] = timer;
        if (!event) timer->value = id;
    }
    if (timer->notify != kNone && !x.proc.startThread(*x.proc.lookupSymbol("__hvm_timer"), id, 256u << 10, true)) {
        std::lock_guard lock(s.mu);
        s.all.erase(id);
        return linuxFailure(x, 11);
    }
    x.mem.write<uint32_t>(out, id);
    return 0;
}

int64_t readTime(Ctx& x, GuestPtr at) { return x.mem.read<int32_t>(at) * 1'000'000'000ll + x.mem.read<int32_t>(at + 4); }
void writeTime(Ctx& x, GuestPtr at, int64_t ns) {
    x.mem.write<int32_t>(at, int32_t(ns / 1'000'000'000));
    x.mem.write<int32_t>(at + 4, int32_t(ns % 1'000'000'000));
}
void writeState(Ctx& x, Timer& t, GuestPtr out) {   // struct itimerspec: the interval, then what is left
    const int64_t now = nowOn(t.clock);
    if (t.notify == kNone) advance(t, now);
    writeTime(x, out, t.interval);
    writeTime(x, out + 8, t.due ? std::max<int64_t>(1, t.due - now) : 0);
}

int32_t t_settime(Ctx& x, uint32_t id, int32_t flags, GuestPtr to, GuestPtr old) {
    auto& s = x.proc.service<Timers>();
    std::lock_guard lock(s.mu);
    const auto timer = timerOf(s, id);
    if (!timer || !to) return linuxFailure(x, 22);
    for (const GuestPtr part : {to, to + 8})
        if (x.mem.read<int32_t>(part) < 0 || x.mem.read<uint32_t>(part + 4) >= 1'000'000'000u) return linuxFailure(x, 22);
    const int64_t interval = readTime(x, to), first = readTime(x, to + 8);
    if (old) writeState(x, *timer, old);
    timer->interval = interval;
    timer->due = !first ? 0 : flags & 1 ? first : nowOn(timer->clock) + first;   // TIMER_ABSTIME
    timer->overrun = 0;
    return 0;
}
int32_t t_gettime(Ctx& x, uint32_t id, GuestPtr out) {
    auto& s = x.proc.service<Timers>();
    std::lock_guard lock(s.mu);
    const auto timer = timerOf(s, id);
    if (!timer) return linuxFailure(x, 22);
    writeState(x, *timer, out);
    return 0;
}
int32_t t_overrun(Ctx& x, uint32_t id) {
    auto& s = x.proc.service<Timers>();
    std::lock_guard lock(s.mu);
    const auto timer = timerOf(s, id);
    return timer ? timer->overrun : linuxFailure(x, 22);
}
int32_t t_delete(Ctx& x, uint32_t id) {
    auto& s = x.proc.service<Timers>();
    std::lock_guard lock(s.mu);
    const auto timer = timerOf(s, id);
    if (!timer) return linuxFailure(x, 22);
    timer->deleted = true;   // its thread sees it and ends
    s.all.erase(id);
    return 0;
}

} // namespace

void registerTimers(Process& p) {
    p.def<&timerThread>("__hvm_timer");
#define T(F, NAME, WHAT) supportDef<&F>(p, std::string("android:") + NAME, SupportStatus::Real, WHAT)
    T(t_create, "timer_create", "calls a function on a thread of its own, raises a signal, or only counts");
    T(t_settime, "timer_settime", "once or again and again, by the game's clock");
    T(t_gettime, "timer_gettime", "what is left");
    T(t_overrun, "timer_getoverrun", "how often it was missed before the last call");
    T(t_delete, "timer_delete", "ends the timer and its thread");
#undef T
}

} // namespace Hydrogen::Runtime::Android
