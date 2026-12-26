// Slow motion and fast forward (runtime/GuestClock.hpp): every clock that a game reads and every wait that it asks for go
// by the player's speed, with its frames, its sound and its touches. A slow or busy machine can't make a check fail: what
// can only come out longer there has a lower limit, and what has to be quick gets several tries.
#include "runtime/GuestClock.hpp"
#include "runtime/Session.hpp"
#include "runtime/android/Jni.hpp"
#include "runtime/audio/Audio.hpp"
#include "runtime/foundation/Foundation.hpp"
#include "runtime/uikit/UIKit.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;
namespace fs = std::filesystem;

namespace {

using Check = std::function<void(bool, const char*)>;
using Phone = std::chrono::steady_clock;
double phoneNow() { return std::chrono::duration<double>(Phone::now().time_since_epoch()).count(); }
void phoneSleeps(double seconds) { std::this_thread::sleep_for(std::chrono::duration<double>(seconds)); }

struct Folder {
    fs::path path;
    explicit Folder(const char* name) : path(fs::temp_directory_path() / (std::string("hvm-speed-") + name)) {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~Folder() { std::error_code ec; fs::remove_all(path, ec); }
};

struct Game {
    Folder home;
    Process p;
    CPU::Cpu& cpu;
    Ctx x;
    ObjC::Runtime& r;
    GuestPtr out;
    explicit Game(const char* name, bool android = false, const std::string& record = {}, const std::string& replay = {})
        : home(name), p(config(home, android, record, replay)), cpu(p.mainThread().cpu), x{p, cpu, p.mem()}, r(ObjC::rt(p)), out(p.heap().allocZeroed(64)) {
        cpu.r[CPU::kSP] = p.heap().allocZeroed(65536) + 65536 - 256;
        p.mainThread().errnoAddr = p.heap().allocZeroed(4);   // this thread wasn't started the usual way
    }
    static ProcessConfig config(const Folder& home, bool android, const std::string& record, const std::string& replay) {
        ProcessConfig cfg;
        cfg.homePath = home.path.string();
        cfg.recordPath = record;
        cfg.replayPath = replay;
        cfg.log = [](LogLevel, const std::string&) {};
        if (android) {
            fs::path dex = "tests/android/java/player-settings.dex";
            if (!fs::exists(dex)) dex = fs::path(__FILE__).parent_path().parent_path() / "android/java/player-settings.dex";
            fs::copy_file(dex, home.path / "classes.dex", fs::copy_options::overwrite_existing);
            cfg.bundlePath = cfg.homePath;
            cfg.androidLib = cfg.homePath + "/libgame.so";
            cfg.phoneMode = true;
        }
        return cfg;
    }
    uint32_t symbol(const std::string& name) {   // an Android game gets the iOS function where the two are the same
        if (const auto at = p.lookupSymbol(name)) return *at;
        return p.lookupSymbol("_" + name.substr(name.find(':') + 1)).value();
    }
    uint64_t call(const char* name, std::initializer_list<uint32_t> args = {}) { return p.callGuest(cpu, symbol(name), args); }
    uint64_t send(uint32_t obj, const char* sel, std::initializer_list<uint32_t> args = {}) { return r.send(cpu, obj, sel, args); }
    uint32_t cls(const char* name) { return r.getClass(name); }
    static double asDouble(uint64_t bits) { double d; std::memcpy(&d, &bits, 8); return d; }
    int64_t java(const char* cls, const char* name) {
        auto& j = Android::jni(p);
        return int64_t(j.invoke(x, j.methodId(cls, name, "()J", false), 0, {}));
    }
    void put(uint32_t at, double seconds) {   // struct timespec
        const int64_t ns = std::llround(seconds * 1e9);
        p.mem().write<uint32_t>(out + at, uint32_t(ns / 1'000'000'000));
        p.mem().write<uint32_t>(out + at + 4, uint32_t(ns % 1'000'000'000));
    }
    double time(uint32_t at, double unit) { return p.mem().read<uint32_t>(out + at) + p.mem().read<uint32_t>(out + at + 4) * unit; }
};

// ---------------------------------------------------------------------------- the clock itself ---

void clockItself(const Check& check) {
    GuestClock::reset();
    const int64_t before = std::chrono::duration_cast<std::chrono::nanoseconds>(Phone::now().time_since_epoch()).count();
    const int64_t game = GuestClock::nowNs();
    const int64_t after = std::chrono::duration_cast<std::chrono::nanoseconds>(Phone::now().time_since_epoch()).count();
    check(before <= game && game <= after && GuestClock::leadNs() == 0 && GuestClock::speed() == 1, "speed: without a choice the game's clock is the phone's");

    using namespace std::chrono_literals;
    GuestClock::setSpeed(2);
    const bool twice = GuestClock::until(100ms, 1s) == 50ms && GuestClock::until(100ms, 20ms) == 20ms && GuestClock::until(0ns, 1s) == 0ns &&
                       GuestClock::until(-5ms, 1s) == 0ns && GuestClock::until(1ns, 1s) == 1ns && GuestClock::until(GuestClock::time_point::max(), 1s) == 1s;
    GuestClock::setSpeed(0.25);
    const bool quarter = GuestClock::until(100ms, 1s) == 400ms && GuestClock::until(100ms, 20ms) == 20ms && GuestClock::until(std::chrono::nanoseconds::max(), 1s) == 1s;
    check(twice && quarter, "speed: a wait lasts as long as the game's clock needs, never less, and never longer than one slice");

    GuestClock::setSpeed(1000);
    const double fastest = GuestClock::speed();
    GuestClock::setSpeed(0.000001);
    const double slowest = GuestClock::speed();
    GuestClock::setSpeed(0);
    GuestClock::setSpeed(-1);
    GuestClock::setSpeed(std::numeric_limits<double>::quiet_NaN());
    check(fastest == GuestClock::kFastest && slowest == GuestClock::kSlowest && GuestClock::speed() == GuestClock::kSlowest, "speed: time never stands still, runs back or runs away");

    // Several threads read while the speed changes all the time: no reading is before the one that came earlier.
    std::atomic<bool> stop{false}, back{false};
    std::atomic<int64_t> newest{0};
    std::vector<std::thread> readers;
    for (int i = 0; i < 3; ++i) readers.emplace_back([&] {
        while (!stop) {
            const int64_t seen = newest.load();   // by any thread, before this one looks
            const int64_t now = GuestClock::nowNs();
            if (now < seen) back = true;
            int64_t old = newest.load();
            while (old < now && !newest.compare_exchange_weak(old, now)) {}
        }
    });
    const double until = phoneNow() + 0.3;
    for (int i = 0; phoneNow() < until; ++i) { GuestClock::setSpeed(i % 3 == 0 ? 0.25 : i % 3 == 1 ? 4 : 1); if (i % 64 == 0) std::this_thread::yield(); }
    stop = true;
    for (auto& t : readers) t.join();
    check(!back && newest.load() > 0, "speed: the clock never goes back, however often the speed changes");
    GuestClock::reset();
}

// Fast forward on a phone that can't keep up. `frames` in each second of the phone, `seconds` long.
void governor(const Check& check) {
    const auto run = [](SpeedGovernor& g, double seconds, bool ticks, const std::function<double(double speed)>& framesPerSecond, double& at) {
        double speed = g.wanted();
        for (const double end = at + seconds; at < end;) {
            at += 1 / framesPerSecond(speed);
            speed = ticks ? g.tick(int64_t(at * 1e9)) : g.shown(int64_t(at * 1e9));
        }
        return speed;
    };
    const auto able = [](double most, double rate) { return [=](double speed) { return std::min(most, rate * speed); }; };
    double at = 1;
    SpeedGovernor fast, slow, weak, own, film;
    fast.want(4); slow.want(4); weak.want(4); own.want(4); film.want(2);
    const double quick = run(fast, 3, true, able(1000, 60), at);
    const double held = run(slow, 5, true, able(120, 60), at);
    const double none = run(weak, 5, true, able(25, 60), at);
    check(quick == 4, "speed: a phone that is quick enough gets the speed that was asked for");
    check(held > 1.7 && held < 3.2, "speed: one that isn't goes as fast as it can");
    check(none == 1, "speed: fast forward is never slower than the game itself");
    const double freed = run(slow, 3, true, able(1000, 60), at);
    check(freed == 4, "speed: it picks up again when the game gets easier");
    // A game with a loop of its own shows 30 pictures a second, and one with a film 24.
    check(run(own, 3, false, able(1000, 30), at) == 4 && run(film, 3, false, able(1000, 24), at) == 2, "speed: a game that shows 30 or 24 pictures a second isn't taken for a slow one");
    SpeedGovernor calm;
    calm.want(0.5);
    check(run(calm, 2, true, able(5, 60), at) == 0.5, "speed: slow motion stays as it is on any phone");
}

// ---------------------------------------------------------------------- what a game can read ---

struct Dial { const char* name; std::function<double()> read; double step; };   // seconds, and how fine it is

// Each clock is read twice, with a pause between. The phone's own time is taken before and after each reading, so the limits hold
// whatever else the machine does. But for one thing: its time service may set the date a little forward or back.
bool runAt(const std::vector<Dial>& dials, double speed, const char* what) {
    bool ok = true;
    for (const auto& dial : dials) {
        bool right = false;
        for (int i = 0; i < 3 && !right; ++i) {
            const double a = phoneNow(), first = dial.read(), b = phoneNow();
            phoneSleeps(0.03);
            const double c = phoneNow(), second = dial.read(), d = phoneNow();
            const double gone = second - first, least = (c - b) * speed - dial.step - 1e-3, most = (d - a) * speed + dial.step + 1e-3;
            right = gone >= least && gone <= most;
            if (!right) std::printf("    %s at %gx: %s went %.4f s, expected %.4f to %.4f\n", what, speed, dial.name, gone, least, most);
        }
        ok = ok && right;
    }
    return ok;
}

std::vector<Dial> iosDials(Game& g) {
    return {
        {"mach_absolute_time", [&g] { return double(g.call("_mach_absolute_time")) / 1e9; }, 1e-6},
        {"CACurrentMediaTime", [&g] { return Game::asDouble(g.call("_CACurrentMediaTime")); }, 1e-6},
        {"CFAbsoluteTimeGetCurrent", [&g] { return Game::asDouble(g.call("_CFAbsoluteTimeGetCurrent")); }, 1e-6},
        {"gettimeofday", [&g] { g.call("_gettimeofday", {g.out, 0}); return g.time(0, 1e-6); }, 1e-6},
        {"clock_gettime, wall", [&g] { g.call("_clock_gettime", {0, g.out}); return g.time(0, 1e-9); }, 1e-6},
        {"clock_gettime, steady", [&g] { g.call("_clock_gettime", {6, g.out}); return g.time(0, 1e-9); }, 1e-6},
        {"std::chrono::steady_clock", [&g] { return double(g.call("__ZNSt3__16chrono12steady_clock3nowEv")) / 1e9; }, 1e-6},
        {"NSProcessInfo", [&g] { return Game::asDouble(g.send(uint32_t(g.send(g.cls("NSProcessInfo"), "processInfo")), "systemUptime")); }, 1e-6},
        {"NSDate", [&g] { return Game::asDouble(g.send(uint32_t(g.send(g.cls("NSDate"), "date")), "timeIntervalSince1970")); }, 1e-6},
    };
}
std::vector<Dial> androidDials(Game& g) {
    return {
        {"clock_gettime, wall", [&g] { g.call("android:clock_gettime", {0, g.out}); return g.time(0, 1e-9); }, 1e-6},
        {"clock_gettime, steady", [&g] { g.call("android:clock_gettime", {1, g.out}); return g.time(0, 1e-9); }, 1e-6},
        {"System.nanoTime", [&g] { return double(g.java("java/lang/System", "nanoTime")) / 1e9; }, 1e-6},
        {"System.currentTimeMillis", [&g] { return double(g.java("java/lang/System", "currentTimeMillis")) / 1e3; }, 1.001e-3},
        {"SystemClock.uptimeMillis", [&g] { return double(g.java("android/os/SystemClock", "uptimeMillis")) / 1e3; }, 1.001e-3},
    };
}

void clocksOfAGame(const Check& check) {
    for (const bool android : {false, true}) {
        const char* what = android ? "Android" : "iOS";
        {
            Game g("clocks", android);
            const auto dials = android ? androidDials(g) : iosDials(g);
            const bool normal = runAt(dials, 1, what);
            const bool set = g.p.setSpeed(0.5) && g.p.wantedSpeed() == 0.5;
            const bool slow = runAt(dials, 0.5, what);
            g.p.setSpeed(4);
            const bool quick = runAt(dials, 4, what);
            g.p.setSpeed(1);
            const bool again = runAt(dials, 1, what);
            check(normal && set && slow && quick && again && !g.p.setSpeed(0) && !g.p.setSpeed(-2),
                  android ? "speed: every clock of an Android game runs at the player's speed" : "speed: every clock of an iPhone game runs at the player's speed");
        }
        check(GuestClock::speed() == 1 && GuestClock::leadNs() == 0, "speed: the next game starts at its own speed, on today's date");
    }
    // The processor time follows as well: some games measure their frames with it.
    Game g("clock");
    const auto work = [&] {
        const double a = double(std::clock()) / CLOCKS_PER_SEC, first = double(uint32_t(g.call("_clock"))) / 1e6, b = double(std::clock()) / CLOCKS_PER_SEC;
        for (volatile int i = 0; i < 20'000'000; i = i + 1) {}
        const double c = double(std::clock()) / CLOCKS_PER_SEC, second = double(uint32_t(g.call("_clock"))) / 1e6, d = double(std::clock()) / CLOCKS_PER_SEC;
        return std::array<double, 3>{second - first, c - b, d - a};
    };
    const auto one = work();
    g.p.setSpeed(0.25);
    const auto quarter = work();
    check(one[0] >= one[1] - 1e-5 && one[0] <= one[2] + 1e-5 && quarter[0] >= quarter[1] / 4 - 1e-5 && quarter[0] <= quarter[2] / 4 + 1e-5, "speed: clock() goes along");
}

// ----------------------------------------------------------------------- what a game waits for ---

struct Wait { const char* name; std::function<void(double seconds)> wait; };

// How long the phone waits for `game` seconds. At any speed never less than they take, and in one of a few tries not much more.
bool lasts(const Wait& w, double game, double speed, double most, const char* what) {
    double best = 1e9;
    for (int i = 0; i < 5; ++i) {
        const double start = phoneNow();
        w.wait(game);
        const double took = phoneNow() - start;
        if (took < game / speed - 0.0012) {   // Java and epoll count in whole milliseconds
            std::printf("    %s at %gx: %s of %g ms ended after %.2f ms, too soon\n", what, speed, w.name, game * 1000, took * 1000);
            return false;
        }
        best = std::min(best, took);
        if (best <= most) return true;
    }
    std::printf("    %s at %gx: %s of %g ms took %.2f ms, expected at most %.2f\n", what, speed, w.name, game * 1000, best * 1000, most * 1000);
    return false;
}

std::vector<Wait> iosWaits(Game& g) {
    const uint32_t mutex = g.p.heap().allocZeroed(64), cond = g.p.heap().allocZeroed(64);
    g.call("_pthread_mutex_init", {mutex, 0});
    g.call("_pthread_cond_init", {cond, 0});
    g.call("_semaphore_create", {0, g.out + 40, 0, 0});
    const uint32_t mach = g.p.mem().read<uint32_t>(g.out + 40);
    const uint32_t gcd = uint32_t(g.call("_dispatch_semaphore_create", {0}));
    const uint32_t condition = uint32_t(g.send(g.cls("NSCondition"), "new"));
    const auto split = [](double s) { return std::pair<uint32_t, uint32_t>(uint32_t(uint64_t(std::llround(s * 1e9))), uint32_t(uint64_t(std::llround(s * 1e9)) >> 32)); };
    const auto bits = [](double s) { uint64_t b; std::memcpy(&b, &s, 8); return std::pair<uint32_t, uint32_t>(uint32_t(b), uint32_t(b >> 32)); };
    return {
        {"usleep", [&g](double s) { g.call("_usleep", {uint32_t(std::lround(s * 1e6))}); }},
        {"nanosleep", [&g](double s) { g.put(0, s); g.call("_nanosleep", {g.out, 0}); }},
        {"select", [&g](double s) { g.p.mem().write<uint32_t>(g.out, 0); g.p.mem().write<uint32_t>(g.out + 4, uint32_t(std::lround(s * 1e6))); g.call("_select", {0, 0, 0, 0, g.out}); }},
        {"mach_wait_until", [&g, split](double s) { const auto [lo, hi] = split(double(g.call("_mach_absolute_time")) / 1e9 + s); g.call("_mach_wait_until", {lo, hi}); }},
        {"semaphore_timedwait", [&g, mach](double s) { g.call("_semaphore_timedwait", {mach, uint32_t(s), uint32_t(std::lround((s - std::floor(s)) * 1e9))}); }},
        {"pthread_cond_timedwait", [&g, mutex, cond](double s) {
             g.put(0, double(guestWallNowNs()) / 1e9 + s);
             g.call("_pthread_mutex_lock", {mutex});
             g.call("_pthread_cond_timedwait", {cond, mutex, g.out});
             g.call("_pthread_mutex_unlock", {mutex});
         }},
        {"dispatch_semaphore_wait", [&g, gcd, split](double s) {
             const auto [lo, hi] = split(s);
             const uint64_t until = g.call("_dispatch_time", {0, 0, lo, hi});
             g.call("_dispatch_semaphore_wait", {gcd, uint32_t(until), uint32_t(until >> 32)});
         }},
        {"NSThread sleep", [&g, bits](double s) { const auto [lo, hi] = bits(s); g.send(g.cls("NSThread"), "sleepForTimeInterval:", {lo, hi}); }},
        {"NSCondition", [&g, bits, condition](double s) {
             const auto [lo, hi] = bits(s);
             const uint32_t date = uint32_t(g.send(g.cls("NSDate"), "dateWithTimeIntervalSinceNow:", {lo, hi}));
             g.send(condition, "lock");
             g.send(condition, "waitUntilDate:", {date});
             g.send(condition, "unlock");
         }},
        {"a timer", [&g](double s) {
             bool fired = false;
             auto& loop = Foundation::mainRunLoop(g.p);
             loop.addTimer(s, 0, false, [&](CPU::Cpu&) { fired = true; });
             while (!fired) loop.runOnce(g.cpu, 1, "kCFRunLoopDefaultMode");
         }},
    };
}
std::vector<Wait> androidWaits(Game& g) {
    const uint32_t sem = g.p.heap().allocZeroed(16), word = g.p.heap().allocZeroed(16);
    g.call("android:sem_init", {sem, 0, 0});
    const uint32_t steady = uint32_t(g.call("android:timerfd_create", {1, 0})), dated = uint32_t(g.call("android:timerfd_create", {0, 0}));
    g.call("android:ALooper_prepare", {1});
    const auto goesOff = [&g](uint32_t fd, uint32_t flags, double at) {
        g.put(16, 0);
        g.put(24, at);
        g.call("android:timerfd_settime", {fd, flags, g.out + 16, 0});
        g.call("android:read", {fd, g.out + 40, 8});
    };
    return {
        {"usleep", [&g](double s) { g.call("android:usleep", {uint32_t(std::lround(s * 1e6))}); }},
        {"sem_timedwait", [&g, sem](double s) { g.put(0, double(guestWallNowNs()) / 1e9 + s); g.call("android:sem_timedwait", {sem, g.out}); }},
        {"futex", [&g, word](double s) { g.put(0, s); g.call("android:syscall", {240, word, 0, 0, g.out}); }},
        {"ALooper_pollAll", [&g](double s) { g.call("android:ALooper_pollAll", {uint32_t(std::lround(s * 1000)), 0, 0, 0}); }},
        {"a timer", [goesOff, steady](double s) { goesOff(steady, 0, s); }},
        {"a timer set to a time", [&g, goesOff, steady](double s) { g.call("android:clock_gettime", {1, g.out}); goesOff(steady, 1, g.time(0, 1e-9) + s); }},
        {"a timer set to a time of day", [&g, goesOff, dated](double s) { g.call("android:clock_gettime", {0, g.out}); goesOff(dated, 1, g.time(0, 1e-9) + s); }},
    };
}

void waitsOfAGame(const Check& check) {
    for (const bool android : {false, true}) {
        const char* what = android ? "Android" : "iOS";
        Game g("waits", android);
        const auto waits = android ? androidWaits(g) : iosWaits(g);
        bool normal = true, slow = true, quick = true;
        for (const auto& w : waits) normal &= lasts(w, 0.005, 1, 0.012, what);
        g.p.setSpeed(0.25);
        for (const auto& w : waits) slow &= lasts(w, 0.015, 0.25, 0.08, what);
        g.p.setSpeed(4);
        for (const auto& w : waits) quick &= lasts(w, 0.2, 4, 0.1, what);
        check(normal, android ? "speed: a short wait of an Android game ends when it asked for" : "speed: a short wait of an iPhone game ends when it asked for");
        check(slow, android ? "speed: every wait of an Android game is longer in slow motion" : "speed: every wait of an iPhone game is longer in slow motion");
        check(quick, android ? "speed: every wait of an Android game is shorter in fast forward" : "speed: every wait of an iPhone game is shorter in fast forward");
    }
    // The speed changes in the middle of a wait: a game asleep for a minute, and a timer that repeats.
    Game g("change", true);
    double woke = 0;
    std::atomic<bool> asleep{false};
    const uint32_t fn = g.p.defineFunction("speedtest_sleep", [&](Ctx& x) {
        asleep = true;
        x.proc.callGuest(x.cpu, g.symbol("android:usleep"), {400000});
        woke = phoneNow();
    });
    g.p.setSpeed(0.1);   // four seconds
    const double start = phoneNow();
    std::thread later([&] { while (!asleep && phoneNow() < start + 2) phoneSleeps(0.001); phoneSleeps(0.02); g.p.setSpeed(8); });
    g.p.callGuest(g.cpu, fn, {});
    later.join();
    check(woke > start && woke - start < 2, "speed: a new speed reaches a game that is asleep");

    g.p.setSpeed(0.1);
    const uint32_t fd = uint32_t(g.call("android:timerfd_create", {1, 0}));
    g.put(16, 0.1);
    g.put(24, 0.3);   // three seconds, and then one after the other
    g.call("android:timerfd_settime", {fd, 0, g.out + 16, 0});
    g.p.setSpeed(8);
    const double set = phoneNow();
    g.call("android:read", {fd, g.out + 40, 8});
    const double first = phoneNow() - set;
    g.call("android:timerfd_gettime", {fd, g.out});
    const double every = g.time(0, 1e-9), left = g.time(8, 1e-9);
    check(first < 1.5 && std::abs(every - 0.1) < 1e-6 && left > 0 && left <= 0.1 + 1e-6, "speed: it reaches a timer that is running, and the game still sees its own numbers");
}

// ------------------------------------------------------------------------ frames, sound, touches ---

void framesOfAGame(const Check& check) {
    Game g("frames");
    auto& loop = Foundation::mainRunLoop(g.p);
    int frames = 0;
    double moved = 0, last = 0, lastSeen = 0;
    std::vector<double> gaps;   // of the phone's time, between two frames
    loop.addFrameHook([&](CPU::Cpu&, double now) {
        ++frames;
        if (last) { moved += now - last; gaps.push_back(phoneNow() - lastSeen); }
        last = now;
        lastSeen = phoneNow();
    });
    const auto run = [&](double seconds) {
        frames = 0;
        moved = last = 0;
        gaps.clear();
        const double start = phoneNow();
        while (phoneNow() < start + seconds) loop.runOnce(g.cpu, 1, "kCFRunLoopDefaultMode");   // it has to wake up for a frame by itself
        return std::pair<double, double>(frames / (phoneNow() - start), frames > 1 ? moved / (frames - 1) : 0);   // in each second of the phone; the game's time between two
    };
    g.p.setSpeed(0.25);
    run(0.1);   // the first two frames come at once
    const auto slow = run(0.8);
    check(slow.first > 3 && slow.first < 17.5 && slow.second > 1 / 63.0, "speed: slow motion shows the game's frames one after the other, a quarter as often");
    std::pair<double, double> quick;
    for (int i = 0; i < 6 && quick.first < 90; ++i) {
        g.p.setSpeed(2);
        quick = run(0.4);
    }
    check(quick.first > 90 && quick.first < 126 && quick.second < 1 / 45.0, "speed: fast forward runs twice as many frames, each as long for the game as before");
    // Four times as fast: a wait of the wrong length has no even beat there that it could settle into.
    double even = 0;   // how many of the frames come when they should, and not two at once after a pause
    for (int i = 0; i < 6 && even < 0.6; ++i) {
        g.p.setSpeed(4);
        run(0.4);
        even = double(std::count_if(gaps.begin(), gaps.end(), [](double gap) { return gap > 0.6 / 240 && gap < 1.5 / 240; })) / double(std::max<size_t>(gaps.size(), 1));
    }
    check(even >= 0.6, "speed: fast forward is smooth");
}

void soundOfAGame(const Check& check) {
    using Audio::Mixer;
    // A sound that gets louder with every sample says how far it has been played.
    auto ramp = std::make_shared<std::vector<int16_t>>(size_t(60000));
    for (size_t i = 0; i < 30000; ++i) (*ramp)[2 * i] = (*ramp)[2 * i + 1] = int16_t(i);
    const auto played = [&](double speed, float pitch) {
        Mixer m;
        m.setSpeed(speed);
        m.play(ramp, Mixer::kRate, {1, 0, pitch});
        std::vector<float> l(441), r(441);
        for (int i = 0; i < 10; ++i) m.render(l.data(), r.data(), l.size());
        return double(l.back()) * 32768 / 4409;   // of the 4410 samples that a tenth of a second has
    };
    const auto near = [](double a, double b) { return std::abs(a - b) < 0.01 * b; };
    const bool plain = near(played(1, 1), 1) && near(played(0.5, 1), 0.5) && near(played(2, 1), 2) && near(played(4, 1), 4) && near(played(2, 1.5f), 3) && near(played(0.25, 2), 0.5);
    check(plain, "speed: sound plays that much slower or faster, on top of the game's own pitch");
    Game g("sound");
    const auto game = [&] {
        const auto voice = g.p.mixer().play(ramp, Mixer::kRate, {});
        std::vector<float> l(441), r(441);
        for (int i = 0; i < 10; ++i) g.p.mixer().render(l.data(), r.data(), l.size());
        g.p.mixer().stop(voice);
        g.p.mixer().release(voice);
        return double(l.back()) * 32768 / 4409;
    };
    const double before = game();
    g.p.setSpeed(2);
    const double during = game();
    g.p.setSpeed(1);
    check(near(before, 1) && near(during, 2) && near(game(), 1), "speed: the player's speed reaches the game's sound, and leaves it again");
}

void touchesOfAGame(const Check& check) {
    Game g("touches");
    auto& r = g.r;
    UIKit::ui(g.x).app = r.createInstance(r.getClass("UIApplication"));
    int taps = 0, held = 0;
    auto cls = r.defineClass("HVMSpeedTapView", "UIView");
    cls.method("touchesBegan:withEvent:", [&](Ctx& rx) { taps = int(r.send(rx.cpu, uint32_t(r.send(rx.cpu, rx.cpu.r[2], "anyObject")), "tapCount")); }, "v@:@@");
    cls.method("held:", [&](Ctx& rx) { if (int32_t(r.send(rx.cpu, rx.cpu.r[2], "state")) == 1) ++held; }, "v@:@");
    const auto frame = [&](uint32_t c) { return UIKit::sendRect(g.x, uint32_t(r.send(g.cpu, c, r.selAlloc)), r.sel("initWithFrame:"), {0, 0, 320, 480}); };
    const uint32_t window = frame(r.getClass("UIWindow"));
    g.send(window, "makeKeyAndVisible");
    const uint32_t view = frame(cls.cls());
    g.send(window, "addSubview:", {view});
    float at = 20;
    const auto touch = [&](TouchPhase phase) { g.p.injectTouch(phase, at, 100, 1); UIKit::deliverPendingInput(g.x); };
    const auto twoTaps = [&](double pause) {   // both at a place of their own
        at += 60;
        touch(TouchPhase::Began); touch(TouchPhase::Ended);
        const double lifted = phoneNow();
        phoneSleeps(pause);
        touch(TouchPhase::Began); touch(TouchPhase::Ended);
        return std::pair<int, double>(taps, phoneNow() - lifted);
    };
    // One that a finger does in time stays a double tap, whatever the speed, and one that takes too long doesn't become one.
    bool doubles = true, singles = true;
    for (const double speed : {0.25, 1.0, 4.0}) {
        g.p.setSpeed(speed);
        std::pair<int, double> quick;
        for (int i = 0; i < 4 && !(quick.second && quick.second < 0.33); ++i) { at = 20; quick = twoTaps(0.15); phoneSleeps(0.4); }
        doubles &= quick.first == 2;
        singles &= twoTaps(0.4).first == 1;
        phoneSleeps(0.4);
        at = 20;
    }
    check(doubles && singles, "speed: a double tap is as quick for the finger as ever");

    const uint32_t press = uint32_t(g.send(uint32_t(g.send(g.cls("UILongPressGestureRecognizer"), "alloc")), "initWithTarget:action:", {view, r.sel("held:")}));
    g.send(view, "addGestureRecognizer:", {press});
    auto& loop = Foundation::mainRunLoop(g.p);
    bool holds = true;
    for (const double speed : {0.25, 4.0}) {
        g.p.setSpeed(speed);
        held = 0;
        const double start = phoneNow();
        touch(TouchPhase::Began);
        while (!held && phoneNow() < start + 5) loop.runOnce(g.cpu, 0.01, "kCFRunLoopDefaultMode");
        const double took = phoneNow() - start;
        touch(TouchPhase::Ended);
        if (took < 0.49 || took > 1.5) { holds = false; std::printf("    at %gx a finger had to stay down for %.2f s\n", speed, took); }
    }
    check(holds, "speed: a long press takes the finger half a second at any speed");
}

void recordedSessions(const Check& check) {
    const Folder place("recording");
    const std::string file = (place.path / "session.hvmrec").string();
    {   // As on the phone, where each session is recorded for a problem report.
        Game g("recorded", false, file);
        check(g.p.setSpeed(0.25) && g.p.setSpeed(0.25) && GuestClock::speed() == 0.25 && g.p.setSpeed(4) && g.p.setSpeed(1), "speed: a session can be recorded at any speed");
    }
    Game g("replayed", false, {}, file);
    std::vector<double> speeds;
    for (const auto& e : g.p.session().events())
        if (e.kind == SessionEvent::Kind::Speed) speeds.push_back(e.x);
    check(speeds == std::vector<double>{0.25, 4, 1}, "speed: the recording says when the player changed it");
    check(!g.p.setSpeed(2) && g.p.wantedSpeed() == 1 && g.p.setSpeed(0.5, true) && GuestClock::speed() == 0.5, "speed: a replay goes by the recording, and by nothing else");
}

} // namespace

int runSpeedTests(const Check& check) {
    clockItself(check);
    governor(check);
    clocksOfAGame(check);
    waitsOfAGame(check);
    framesOfAGame(check);
    soundOfAGame(check);
    touchesOfAGame(check);
    recordedSessions(check);
    return 0;
}
