// Slow motion and fast forward (runtime/GuestClock.hpp): every clock that a game reads and every wait that it asks for go
// by the player's speed, with its frames, its sound and its touches. A slow or busy machine can't make a check fail: what
// can only come out longer there has a lower limit, and what has to be quick gets several tries.
#include "runtime/GuestClock.hpp"
#include "runtime/Session.hpp"
#include "runtime/android/Jni.hpp"
#include "runtime/audio/Audio.hpp"
#include "runtime/foundation/Foundation.hpp"
#include "runtime/gl/HostGL.hpp"
#include "runtime/uikit/UIKit.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <thread>
#include <vector>
#ifdef __linux__
#include <sys/timerfd.h>
#endif
#include <unistd.h>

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
    explicit Folder(const char* name) : path(fs::temp_directory_path() / ("hvm-speed-" + std::to_string(::getpid()) + "-" + name)) {   // two runs at once don't share it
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
    explicit Game(const char* name, bool android = false, const std::string& record = {}, const std::string& replay = {}, std::shared_ptr<HostGL::Platform> gl = {})
        : home(name), p(config(home, android, record, replay, std::move(gl))), cpu(p.mainThread().cpu), x{p, cpu, p.mem()}, r(ObjC::rt(p)), out(p.heap().allocZeroed(64)) {
        cpu.r[CPU::kSP] = p.heap().allocZeroed(65536) + 65536 - 256;
        p.mainThread().errnoAddr = p.heap().allocZeroed(4);   // this thread wasn't started the usual way
    }
    static ProcessConfig config(const Folder& home, bool android, const std::string& record, const std::string& replay, std::shared_ptr<HostGL::Platform> gl) {
        ProcessConfig cfg;
        cfg.hostGL = std::move(gl);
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
    bool typed = speedFrom("0.5") == 0.5 && speedFrom("2") == 2;
    for (const char* wrong : {"", " ", "0", "-2", "fast", "2x", "2 ", "nan", "inf", "1e999"}) typed &= !speedFrom(wrong);
    check(typed, "speed: only a number above 0 is one");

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

    // The date is another of the phone's clocks. Now and then a thread is held up between looking at the two.
    static int looks = 0;
    const auto phoneDate = [] { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); };
    GuestClock::Beside date([] {
        const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        if (++looks % 7 == 0) phoneSleeps(0.003);
        return now;
    });
    bool forward = true, right = true;
    int64_t last = date.nowNs();
    for (const double speed : {0.25, 4.0, 0.1, 1.0, 0.5}) {
        GuestClock::setSpeed(speed);
        for (int i = 0; i < 40; ++i) {
            const int64_t now = date.nowNs();
            forward &= now >= last - 100'000;   // the phone's time service may move it a little
            last = now;
        }
        double off = 1;
        for (int i = 0; i < 5 && off > 0.0005; ++i) off = std::abs(double(date.nowNs() - phoneDate() - GuestClock::leadNs())) / 1e9;
        right &= off <= 0.0005;
    }
    GuestClock::reset();
    check(forward && right, "speed: the date goes along, and never goes back either");

    // A frame in the slowest slow motion takes a sixth of a second, and somebody who closes the game doesn't wait for it.
    GuestClock::setSpeed(0.1);
    double start = phoneNow();
    GuestClock::sleepUntil(GuestClock::now() + 16667us, [] { return false; });
    const double frame = phoneNow() - start;
    start = phoneNow();
    GuestClock::sleepUntil(GuestClock::now() + 10s, [&] { return phoneNow() > start + 0.02; });
    const double stopped = phoneNow() - start;
    check(frame >= 0.1666 && stopped < 5, "speed: a sleep lasts to its end, and ends when it has to");
    // Four seconds of the phone, in one piece, until the player lets go of slow motion.
    GuestClock::setSpeed(0.25);
    start = phoneNow();
    std::thread player([] { phoneSleeps(0.05); GuestClock::setSpeed(8); });
    GuestClock::sleepUntil(GuestClock::now() + 1s, [] { return false; }, 10s);
    const double woken = phoneNow() - start;
    player.join();
    check(woken > 0.1 && woken < 2, "speed: a new speed counts at once for whoever sleeps");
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
    const double held = run(slow, 5, true, able(70, 60), at);
    const double none = run(weak, 5, true, able(11, 60), at);
    SpeedGovernor heavy, heavier;
    heavy.want(4); heavier.want(4);
    const double twice = run(heavy, 5, true, able(25, 60), at), some = run(heavier, 5, true, able(20, 60), at);
    check(quick == 4, "speed: a phone that is quick enough gets the speed that was asked for");
    check(held > 2.4 && held < 3.2, "speed: one that isn't goes as fast as it can");
    SpeedGovernor well;
    well.want(4);
    const double most = run(well, 5, true, able(89, 60), at);
    check(most > 3.3 && most < 4, "speed: a game that runs well comes near the four times that were asked for");
    check(none == 1, "speed: fast forward is never slower than the game itself");
    check(twice > 1.9 && twice < 2.2 && some > 1.5 && some < 1.8, "speed: a game that comes to 20 pictures a second still gets faster");
    const double freed = run(slow, 3, true, able(1000, 60), at);
    check(freed == 4, "speed: it picks up again when the game gets easier");
    // A game with a loop of its own shows 30 pictures a second, and one with a film 24.
    check(run(own, 3, false, able(1000, 30), at) == 4 && run(film, 3, false, able(1000, 24), at) == 2, "speed: a game that shows 30 or 24 pictures a second isn't taken for a slow one");
    // The main loop runs as it should, but the game draws on a thread of its own.
    std::thread::id other;
    std::thread([&] { other = std::this_thread::get_id(); }).join();
    const auto drawsElsewhere = [&](double most, std::thread::id by) {
        SpeedGovernor g;
        g.want(4);
        double speed = 4, shown = 0;
        for (const double end = at + 3; at < end;) {
            at += 1 / (60 * speed);
            speed = g.tick(int64_t(at * 1e9));
            if (at >= shown) { shown = at + 1 / std::min(most, 30 * speed); speed = g.shown(int64_t(at * 1e9), by); }
        }
        return speed;
    };
    check(drawsElsewhere(11, other) == 1 && drawsElsewhere(16, other) < 1.4 && drawsElsewhere(1000, other) == 4 && drawsElsewhere(16, std::this_thread::get_id()) == 4,
          "speed: a game that draws on another thread gets no faster than that one can");
    // It gets stuck now and then for longer than one window, and in the end it stops for good.
    SpeedGovernor stuck;
    stuck.want(4);
    double speed = 4, fastest = 0, shown = 0;
    const double begin = at;
    while (at < begin + 6) {
        at += 1 / (60 * speed);
        speed = stuck.tick(int64_t(at * 1e9));
        if (at >= shown && at < begin + 3) { shown = at + 0.6; speed = stuck.shown(int64_t(at * 1e9), other); }
        if (at > begin + 1 && at < begin + 3) fastest = std::max(fastest, speed);
    }
    check(fastest == 1, "speed: nor when it gets nothing done for a while");
    check(speed == 4, "speed: a thread that doesn't draw any more holds nothing up");
    SpeedGovernor told;
    told.want(4, true);
    check(run(told, 2, true, able(11, 60), at) == 4, "speed: a replay takes the recording's word for it");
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
        {"clock_get_time", [&g] {
             g.call("_host_get_clock_service", {0, 0, g.out + 8});
             g.call("_clock_get_time", {g.p.mem().read<uint32_t>(g.out + 8), g.out});
             return g.time(0, 1e-9);
         }, 1e-6},
        {"NSProcessInfo", [&g] { return Game::asDouble(g.send(uint32_t(g.send(g.cls("NSProcessInfo"), "processInfo")), "systemUptime")); }, 1e-6},
        {"NSDate", [&g] { return Game::asDouble(g.send(uint32_t(g.send(g.cls("NSDate"), "date")), "timeIntervalSince1970")); }, 1e-6},
    };
}
double uptime(Game& g) {
    const GuestPtr path = g.p.heap().allocZeroed(16);
    for (uint32_t i = 0; const char c : std::string("/proc/uptime")) g.p.mem().write<uint8_t>(path + i++, uint8_t(c));
    const uint32_t fd = uint32_t(g.call("android:open", {path, 0, 0}));
    g.p.mem().write<uint64_t>(g.out + 32, 0);
    g.call("android:read", {fd, g.out + 32, 20});
    g.call("android:close", {fd});
    g.p.heap().free(path);
    return std::atof(g.p.readCString(g.out + 32).c_str());
}
std::vector<Dial> androidDials(Game& g) {
    return {
        {"clock_gettime, wall", [&g] { g.call("android:clock_gettime", {0, g.out}); return g.time(0, 1e-9); }, 1e-6},
        {"clock_gettime, steady", [&g] { g.call("android:clock_gettime", {1, g.out}); return g.time(0, 1e-9); }, 1e-6},
        {"System.nanoTime", [&g] { return double(g.java("java/lang/System", "nanoTime")) / 1e9; }, 1e-6},
        {"System.currentTimeMillis", [&g] { return double(g.java("java/lang/System", "currentTimeMillis")) / 1e3; }, 1.001e-3},
        {"SystemClock.uptimeMillis", [&g] { return double(g.java("android/os/SystemClock", "uptimeMillis")) / 1e3; }, 1.001e-3},
        {"/proc/uptime", [&g] { return uptime(g); }, 1.001e-2},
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
    // What was used before a change went by the old speed, whether the game looked in between or not.
    g.p.setSpeed(1);
    const double used = double(std::clock()) / CLOCKS_PER_SEC, told = double(uint32_t(g.call("_clock"))) / 1e6;
    for (volatile int i = 0; i < 20'000'000; i = i + 1) {}
    g.p.setSpeed(8);
    const double now = double(uint32_t(g.call("_clock"))) / 1e6 - told, most = double(std::clock()) / CLOCKS_PER_SEC - used;
    check(now > 0 && now <= most + 0.004, "speed: clock() counts each part at the speed of its time");

    // The first look at the time since the phone was switched on, after a while in slow motion. An hour ago, for each game.
    const double start = phoneNow();
    Game slow("uptime", true);
    slow.p.setSpeed(0.1);
    phoneSleeps(0.2);
    const double up = uptime(slow);
    check(up >= 3600 && up <= 3600.01 + phoneNow() - start, "speed: slow motion doesn't switch the phone on later");
}

// While frames are counted on other threads, the player picks another speed.
void choosing(const Check& check) {
    Game g("choosing");
    std::atomic<bool> stop{false};
    std::vector<std::thread> loops;
    for (int i = 0; i < 3; ++i) loops.emplace_back([&, i] { while (!stop) i ? g.p.noteShown() : g.p.noteTick(); });
    bool holds = true;
    for (const double until = phoneNow() + 0.25; phoneNow() < until;) {
        g.p.setSpeed(4);
        std::this_thread::yield();
        g.p.setSpeed(0.5);
        for (int i = 0; i < 50; ++i) holds &= GuestClock::speed() == 0.5;
    }
    stop = true;
    for (auto& t : loops) t.join();
    check(holds && GuestClock::speed() == 0.5, "speed: the player's last word counts, whatever was measured before it");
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
    g.call("_mach_port_allocate", {0x103, 1, g.out + 40});
    const uint32_t port = g.p.mem().read<uint32_t>(g.out + 40), queue = uint32_t(g.call("_kqueue")), space = g.p.heap().allocZeroed(64);
    const auto split = [](double s) { return std::pair<uint32_t, uint32_t>(uint32_t(uint64_t(std::llround(s * 1e9))), uint32_t(uint64_t(std::llround(s * 1e9)) >> 32)); };
    const auto bits = [](double s) { uint64_t b; std::memcpy(&b, &s, 8); return std::pair<uint32_t, uint32_t>(uint32_t(b), uint32_t(b >> 32)); };
    return {
        {"usleep", [&g](double s) { g.call("_usleep", {uint32_t(std::lround(s * 1e6))}); }},
        {"nanosleep", [&g](double s) { g.put(0, s); g.call("_nanosleep", {g.out, 0}); }},
        {"select", [&g](double s) { g.p.mem().write<uint32_t>(g.out, 0); g.p.mem().write<uint32_t>(g.out + 4, uint32_t(std::lround(s * 1e6))); g.call("_select", {0, 0, 0, 0, g.out}); }},
        {"mach_wait_until", [&g, split](double s) { const auto [lo, hi] = split(double(g.call("_mach_absolute_time")) / 1e9 + s); g.call("_mach_wait_until", {lo, hi}); }},
        {"semaphore_timedwait", [&g, mach](double s) { g.call("_semaphore_timedwait", {mach, uint32_t(s), uint32_t(std::lround((s - std::floor(s)) * 1e9))}); }},
        {"mach_msg", [&g, port, space](double s) { g.call("_mach_msg", {space, 0x102, 0, 28, port, uint32_t(std::lround(s * 1000)), 0}); }},
        {"kevent", [&g, queue, space](double s) { g.put(0, s); g.call("_kevent", {queue, 0, 0, space, 1, g.out}); }},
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

void timersOfAnAndroidGame(const Check& check) {
    Game g("timers", true);
    const auto timer = [&g](uint32_t flags = 0) { return uint32_t(g.call("android:timerfd_create", {1, flags})); };
    const auto set = [&g](uint32_t fd, double every, double at) { g.put(16, every); g.put(24, at); g.call("android:timerfd_settime", {fd, 0, g.out + 16, 0}); };
    const auto left = [&g](uint32_t fd) { g.call("android:timerfd_gettime", {fd, g.out}); return std::pair<double, double>(g.time(0, 1e-9), g.time(8, 1e-9)); };
    const auto read = [&g](uint32_t fd) { return int32_t(g.call("android:read", {fd, g.out + 40, 8})) == 8 ? g.p.mem().read<uint64_t>(g.out + 40) : 0; };
    constexpr uint32_t kNonblock = 0x800;

    // One timer under two numbers: a change counts once, and both know how often it goes off.
    const uint32_t one = timer(), two = uint32_t(g.call("android:dup", {one}));
    set(one, 50, 100);
    g.p.setSpeed(4);
    const auto a = left(one), b = left(two);
    g.call("android:close", {one});
    g.p.setSpeed(2);
    const auto c = left(two);
    const auto near = [](std::pair<double, double> t) { return std::abs(t.first - 50) < 1e-6 && t.second > 90 && t.second <= 100; };
    check(near(a) && near(b) && near(c), "speed: a timer with two descriptors is set to a new speed once");

    // It went off three times and more before the speed changed, and the game hears of it afterwards.
    g.p.setSpeed(1);
    const uint32_t fd = timer(kNonblock);
    set(fd, 0.02, 0.01);
    phoneSleeps(0.06);
    g.p.setSpeed(8);
    const uint64_t missed = read(fd);
    // From then on it runs at the new speed: ten times take 25 ms and not 200.
    double fastest = 1;
    for (int i = 0; i < 5 && fastest > 0.1; ++i) {
        const double start = phoneNow();
        for (uint64_t times = 0; times < 10 && phoneNow() < start + 1;) { times += read(fd); phoneSleeps(0.0005); }
        fastest = std::min(fastest, phoneNow() - start);
    }
    check(missed >= 3 && fastest < 0.1, "speed: a new speed loses nothing that a timer has to tell");

#ifdef __linux__   // where a timer is the system's, and is set again when the speed changes
    // While one thread reads a timer, another closes it, and the next timer gets its number.
    g.p.setSpeed(1);
    const uint32_t closed = timer();
    set(closed, 0, 0.001);
    uint32_t next = 0;
    const uint32_t reads = g.symbol("_read");
    g.p.defineFunction("_read", [&](Ctx& x) {
        g.call("android:close", {closed});
        g.p.setSpeed(2);
        next = timer();
        set(next, 50, 100);
        x.cpu.r[0] = 8;
    });
    g.call("android:read", {closed, g.out + 40, 8});
    g.p.defineData("_read", reads);
    check(next == closed && near(left(next)), "speed: a timer has nothing to do with the one that had its number before");

    // The same with dup2, in the moment when the phone knows of the change already: `old` went off before the speed changed, so
    // it is still to be set for the new one after it was read.
    g.p.setSpeed(1);
    const uint32_t keeps = timer(), old = timer();
    set(keeps, 50, 100);
    set(old, 0, 0.001);
    phoneSleeps(0.02);
    g.p.setSpeed(2);
    const uint32_t dups = g.symbol("_dup2");
    std::atomic<bool> wasRead{false}, replaced{false}, done{false};
    const auto waitFor = [](const std::atomic<bool>& what, double seconds) { for (const double until = phoneNow() + seconds; !what && phoneNow() < until;) phoneSleeps(0.001); };
    g.p.defineFunction("_read", [&](Ctx& x) {
        x.cpu.r[0] = uint32_t(::read(int(x.cpu.r[0]), g.p.mem().host(x.cpu.r[1]), 8));
        wasRead = true;
        waitFor(replaced, 2);
    });
    g.p.defineFunction("_dup2", [&](Ctx& x) {
        const int from = int(x.cpu.r[0]), to = int(x.cpu.r[1]);
        x.cpu.r[0] = uint32_t(::dup2(from, to));
        replaced = true;
        waitFor(done, 0.2);   // the other thread gets on, or waits for this one
    });
    CPU::Cpu reader;
    reader.r[CPU::kSP] = g.p.heap().allocZeroed(65536) + 65536 - 256;
    const uint32_t readAt = g.symbol("android:read");
    uint64_t got = 0;
    std::thread other([&] { got = g.p.callGuest(reader, readAt, {old, g.out + 48, 8}); done = true; });
    waitFor(wasRead, 2);
    const uint32_t now = uint32_t(g.call("android:dup2", {keeps, old}));
    other.join();
    g.p.defineData("_read", reads);
    g.p.defineData("_dup2", dups);
    check(uint32_t(got) == 8 && replaced && now == old && near(left(keeps)) && near(left(old)), "speed: nor with the one that dup2 has replaced");

    // One thread sets the timer behind a number while another gives that number to another timer, each time a little later.
    // Whichever is set: what the game sees of each has to be what the system does.
    g.p.setSpeed(1);
    const uint32_t first = timer(), second = timer(), number = timer(), dup2At = g.symbol("android:dup2");
    std::atomic<int> turn{0}, given{0};
    constexpr int kTurns = 2000;
    std::thread giver([&] {
        for (int i = 1; i <= kTurns; ++i) {
            while (turn < i) {}
            for (volatile int wait = 0; wait < i % 400; wait = wait + 1) {}
            g.p.callGuest(reader, dup2At, {second, number});
            given = i;
        }
    });
    int mixedUp = 0;
    for (int i = 1; i <= kTurns; ++i) {
        g.call("android:dup2", {first, number});
        turn = i;
        set(number, i, 5000);
        while (given < i) {}
        for (const uint32_t one : {first, second}) {
            itimerspec real{};
            ::timerfd_gettime(int(one), &real);
            mixedUp += left(one).first != double(real.it_interval.tv_sec);
        }
    }
    giver.join();
    check(!mixedUp, "speed: a timer is set as a whole, also while its number changes hands");
#endif

    // The first time out of many, at about the moment when the speed changes, each time a little earlier or later. What gets
    // lost there would come back 1000 seconds later.
    int lost = 0;
    for (int i = 0; i < 4000; ++i) {
        g.p.setSpeed(1);
        set(fd, 1000, 60e-6);
        const double due = phoneNow() + 30e-6 + (i % 400) * 1e-7;
        while (phoneNow() < due) {}
        g.p.setSpeed(2);
        bool went = false;
        for (const double end = phoneNow() + 0.05; !went && phoneNow() < end;) went = read(fd) > 0;
        lost += !went;
    }
    check(!lost, "speed: also when it goes off at that very moment");

    g.p.setSpeed(0.1);
    const uint32_t far = timer(kNonblock);
    set(far, 0, 2147483647);
    check(!read(far) && left(far).second > 1e8, "speed: the longest time in the slowest slow motion isn't over at once");

    // Another thread changes the speed while the game sets a timer: each time a little later. Two milliseconds of the phone
    // are then 16 of the timer.
    std::atomic<int> round{0}, changed{0};
    constexpr int kRounds = 300;
    std::thread player([&] {
        for (int i = 1; i <= kRounds; ++i) {
            while (round < i) {}
            for (volatile int wait = 0; wait < i * 8; wait = wait + 1) {}
            g.p.setSpeed(8);
            changed = i;
        }
    });
    int wrong = 0;
    for (int i = 1; i <= kRounds; ++i) {
        g.p.setSpeed(0.1);
        round = i;
        set(far, 0, 1000);
        while (changed < i) {}
        const double before = left(far).second;
        phoneSleeps(0.002);
        wrong += before - left(far).second < 0.0159;
    }
    player.join();
    check(!wrong, "speed: a timer that is set at that very moment gets the new speed too");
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

// A game with two pictures on the screen, each with its own drawable.
struct TwoLayers final : HostGL::Platform {
    static int32_t& bound() { static int32_t rb = 1; return rb; }
    static void getIntegerv(uint32_t pname, int32_t* out) { *out = pname == 0x8CA7 ? bound() : 0; }   // GL_RENDERBUFFER_BINDING
    std::map<uint32_t, int> shown;
    const char* name() const override { return "speed-test"; }
    void* createContext(int, void*, bool& desktop) override { desktop = false; return new uint8_t(1); }
    void destroyContext(void* p) override { delete static_cast<uint8_t*>(p); }
    bool makeCurrent(void*) override { return true; }
    void* proc(void*, const char* n) override { return std::string(n) == "glGetIntegerv" ? reinterpret_cast<void*>(&getIntegerv) : nullptr; }
    bool drawableStorage(void*, uint32_t, int, int, bool& handled) override { handled = true; return true; }
    bool presentDirect(void*, uint32_t layer) override { ++shown[layer]; return true; }
};
void picturesOfAGame(const Check& check) {
    const auto screen = std::make_shared<TwoLayers>();
    Game g("pictures", false, {}, {}, screen);
    const uint32_t cls = g.cls("EAGLContext"), ctx = uint32_t(g.send(uint32_t(g.send(cls, "alloc")), "initWithAPI:", {2}));
    g.send(cls, "setCurrentContext:", {ctx});
    for (int32_t i : {1, 2}) { TwoLayers::bound() = i; HostGL::renderbufferStorageFromDrawable(g.p, ctx, 0x100 + uint32_t(i), 320, 480); }
    g.p.setSpeed(4);
    bool ok = true;
    const double start = phoneNow();
    for (int i = 0; i < 60; ++i) {
        TwoLayers::bound() = 1 + i % 2;
        uint32_t layer = 0; int w = 0, h = 0; std::vector<uint8_t> rgba; bool direct = false;
        ok &= HostGL::presentRenderbuffer(g.p, ctx, layer, w, h, rgba, direct) && direct;
    }
    const int most = int((phoneNow() - start) / 0.015) + 1, a = screen->shown[0x101], b = screen->shown[0x102];
    check(ok && a >= 4 && b >= 4 && a <= most && b <= most, "speed: fast forward leaves out pictures of each layer, and never all of one");
    g.send(cls, "setCurrentContext:", {0});

    // A swap that shows nothing says nothing about how fast the game is.
    Game android("swaps", true);
    android.p.setSpeed(4);
    for (int i = 0; i < 7; ++i) { android.call("android:eglSwapBuffers", {1, 0xdead}); phoneSleeps(0.05); }
    check(GuestClock::speed() == 4, "speed: only pictures that are shown count");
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
    int spot = 0;
    const auto touch = [&](TouchPhase phase) { g.p.injectTouch(phase, float(20 + spot % 5 * 60), float(100 + spot / 5 % 6 * 60), 1); UIKit::deliverPendingInput(g.x); };
    const auto twoTaps = [&](double pause, double then = 0) {   // each time in another place, so that the last two don't count
        ++spot;
        touch(TouchPhase::Began); touch(TouchPhase::Ended);
        const double lifted = phoneNow();
        phoneSleeps(pause);
        if (then) g.p.setSpeed(then);
        touch(TouchPhase::Began); touch(TouchPhase::Ended);
        return std::pair<int, double>(taps, phoneNow() - lifted);
    };
    // One that a finger does in time stays a double tap, whatever the speed, and one that takes too long doesn't become one.
    bool doubles = true, singles = true;
    for (const double speed : {0.25, 1.0, 4.0}) {
        g.p.setSpeed(speed);
        std::pair<int, double> quick;
        for (int i = 0; i < 4 && !(quick.second && quick.second < 0.33); ++i) quick = twoTaps(0.15);
        doubles &= quick.first == 2;
        singles &= twoTaps(0.4).first == 1;
    }
    check(doubles && singles, "speed: a double tap is as quick for the finger as ever");
    // The speed changes between the two, in either direction.
    bool across = true;
    for (const auto& [first, then, pause, count] : std::vector<std::tuple<double, double, double, int>>{{4, 0.25, 0.15, 2}, {0.25, 4, 0.4, 1}}) {
        int got = 0;
        for (int i = 0; i < 4 && got != count; ++i) { g.p.setSpeed(first); got = twoTaps(pause, then).first; }
        across &= got == count;
    }
    check(across, "speed: also when the speed changes between the two taps");

    const uint32_t press = uint32_t(g.send(uint32_t(g.send(g.cls("UILongPressGestureRecognizer"), "alloc")), "initWithTarget:action:", {view, r.sel("held:")}));
    g.send(view, "addGestureRecognizer:", {press});
    auto& loop = Foundation::mainRunLoop(g.p);
    bool holds = true;
    for (const auto& [speed, then] : std::vector<std::pair<double, double>>{{0.25, 0.25}, {4, 4}, {4, 0.25}, {0.25, 4}}) {
        g.p.setSpeed(speed);
        held = 0;
        const double start = phoneNow();
        touch(TouchPhase::Began);
        while (!held && phoneNow() < start + 3) {
            if (phoneNow() > start + 0.1) g.p.setSpeed(then);
            loop.runOnce(g.cpu, 0.01, "kCFRunLoopDefaultMode");
        }
        const double took = phoneNow() - start;
        touch(TouchPhase::Ended);
        if (took < 0.49 || took > 1.5) { holds = false; std::printf("    at %gx and then %gx a finger had to stay down for %.2f s\n", speed, then, took); }
    }
    check(holds, "speed: a long press takes the finger half a second at any speed, and when that changes");
}

void recordedSessions(const Check& check) {
    const Folder place("recording");
    const std::string file = (place.path / "session.hvmrec").string();
    {   // As on the phone, where each session is recorded for a problem report.
        Game g("recorded", false, file);
        const bool set = g.p.setSpeed(0.25) && g.p.setSpeed(0.25) && GuestClock::speed() == 0.25 && g.p.setSpeed(4);
        for (const double until = phoneNow() + 2; GuestClock::speed() == 4 && phoneNow() < until; phoneSleeps(0.1)) g.p.noteTick();   // a phone that can't keep up
        check(set && GuestClock::speed() == 1 && g.p.wantedSpeed() == 4 && g.p.setSpeed(0.5), "speed: a session can be recorded at any speed");
    }
    Game g("replayed", false, {}, file);
    std::vector<double> speeds;
    for (const auto& e : g.p.session().events())
        if (e.kind == SessionEvent::Kind::Speed) speeds.push_back(e.x);
    check(speeds == std::vector<double>{0.25, 4, 1, 0.5}, "speed: the recording says how fast the game went, and when that changed");
    bool goes = !g.p.setSpeed(2) && g.p.wantedSpeed() == 1 && g.p.setSpeed(4, true);
    for (int i = 0; i < 6; ++i) { g.p.noteTick(); phoneSleeps(0.1); }
    check(goes && GuestClock::speed() == 4, "speed: a replay goes by the recording, and by nothing else");
}

// A game that waits until a time, in the replay of a session whose phone had been on for a while longer.
void replayedWaits(const Check& check) {
    const Folder place("waits-again");
    const std::string file = (place.path / "session.hvmrec").string();
    const int64_t ahead = 2'000'000'000, then = GuestClock::nowNs() + ahead;
    std::ofstream(file) << "HVMREC 2 seed=1 wall=0 app=test\n0 0/0 clock mach_absolute " << then << "\n";
    Game g("waits-replayed", false, {}, file);
    const auto waits = [&g] {
        const uint64_t until = g.call("_mach_absolute_time") + 20'000'000;
        const double start = phoneNow();
        g.call("_mach_wait_until", {uint32_t(until), uint32_t(until >> 32)});
        return std::pair<uint64_t, double>(until - 20'000'000, phoneNow() - start);
    };
    const auto [recorded, first] = waits();
    const auto [own, second] = waits();   // the recording has no more
    check(int64_t(recorded) == then && first > 0.015 && first < 1 && own > recorded && own < recorded + 1'000'000'000 && second > 0.015 && second < 1,
          "speed: a replayed game waits as long as it did, on any phone");
    // The game holds a time, and looks at the clock once more before it waits for it: that is where the recording ends.
    std::ofstream(file) << "HVMREC 2 seed=1 wall=0 app=test\n0 0/0 clock mach_absolute " << then << "\n";
    Game last("waits-replayed-once-more", false, {}, file);
    const uint64_t until = last.call("_mach_absolute_time") + 20'000'000;
    last.call("_mach_absolute_time");
    const double start = phoneNow();
    last.call("_mach_wait_until", {uint32_t(until), uint32_t(until >> 32)});
    const double took = phoneNow() - start;
    check(took > 0.01 && took < 1, "speed: also for a time from before the recording's end");
    // A recording whose phone had just been switched on, and a time that never comes.
    std::ofstream(file) << "HVMREC 2 seed=1 wall=0 app=test\n0 0/0 clock mach_absolute 1000\n";
    Session young;
    young.startReplay(file);
    const uint64_t first1000 = young.replayedTime(5'000);
    check(first1000 == 1000 && young.replayedTime(6'000) == 2000 && young.ownTime(3000) == 7000 && young.ownTime(UINT64_MAX) == INT64_MAX && young.ownTime(INT64_MAX - 1) == INT64_MAX,
          "speed: a time that never comes doesn't come in a replay either");
}

} // namespace

int runSpeedTests(const Check& check) {
    clockItself(check);
    governor(check);
    clocksOfAGame(check);
    choosing(check);
    waitsOfAGame(check);
    timersOfAnAndroidGame(check);
    framesOfAGame(check);
    picturesOfAGame(check);
    soundOfAGame(check);
    touchesOfAGame(check);
    recordedSessions(check);
    replayedWaits(check);
    return 0;
}
