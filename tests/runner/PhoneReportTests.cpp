// What the logs of a player's phone showed: a search that used up the phone's memory, a game that waits for itself, and an
// iPad game with the screen of a phone.
#include "loader/Plist.hpp"
#include "runtime/MemoryDiagnostics.hpp"
#include "runtime/Process.hpp"
#include "runtime/foundation/Foundation.hpp"
#include "runtime/objc/ObjC.hpp"
#include "runtime/uikit/UIKit.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

using namespace Hydrogen;
using namespace Hydrogen::Runtime;

namespace {

using Check = std::function<void(bool, const char*)>;

// Waits for something that is about to happen, and not forever.
template <class Is> bool until(const Is& is) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!is()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    return true;
}

struct Game {
    Process p;
    CPU::Cpu& cpu;
    Ctx x;
    explicit Game(const char* name, bool tablet = false) : p(config(name)), cpu(p.mainThread().cpu), x{p, cpu, p.mem()} {
        auto info = Plist::Value::makeDict();
        info->set("UIDeviceFamily", Plist::Value::makeInt(tablet ? 2 : 1));
        p.setInfoPlist(info);
        const uint32_t stack = p.heap().allocZeroed(64 << 10);
        cpu.r[CPU::kSP] = stack + (64 << 10) - 256;
    }
    static ProcessConfig config(const std::string& name) {
        ProcessConfig c;
        c.homePath = "/tmp/hvm_phone_report_" + name;
        c.log = [](LogLevel, const std::string&) {};
        return c;
    }
    uint32_t call(const char* fn, std::vector<uint32_t> args) { return uint32_t(p.callGuest(cpu, *p.lookupSymbol(fn), args)); }
};

// A thread that signals and waits at once must not take the signal from one that was waiting already. On iOS a signal
// belongs to the thread that it woke, and games count on that when two of them pass a frame to and fro.
void semaphores(const Check& check) {
    static Game* game;
    static std::atomic<uint32_t> semaphore, got;
    static std::atomic<bool> waits;
    Game g("semaphores");
    game = &g;
    int stolen = 0, woken = 0, unknown = 0;
    for (int i = 0; i < 20; ++i) {
        semaphore = g.call("_dispatch_semaphore_create", {0});
        got = 99;
        waits = false;
        const uint32_t fn = g.p.registerHostFunction("phone_report_waiter", [](Ctx& x) {
            waits = true;
            const uint64_t until = 5'000'000'000ull;
            const uint64_t due = x.proc.callGuest(x.cpu, *x.proc.lookupSymbol("_dispatch_time"), {0, 0, uint32_t(until), uint32_t(until >> 32)});
            got = uint32_t(x.proc.callGuest(x.cpu, *x.proc.lookupSymbol("_dispatch_semaphore_wait"), {semaphore, uint32_t(due), uint32_t(due >> 32)}));
        });
        const uint32_t thread = g.p.startThread(fn, 0, 64u << 10, false);
        // It says so once it is in the list of those who wait.
        until([&] { const GuestThread* t = waits ? g.p.findThread(thread) : nullptr; const char* in = t ? t->blockedIn.load() : nullptr; return in && !std::strcmp(in, "dispatch_semaphore_wait"); });
        if (g.call("_dispatch_semaphore_signal", {semaphore}) == 0) ++unknown;
        if (g.call("_dispatch_semaphore_wait", {semaphore, 0, 0}) == 0) ++stolen;
        else if (g.p.joinThread(thread, nullptr) && got == 0) { ++woken; continue; }
        g.call("_dispatch_semaphore_signal", {semaphore});
        g.p.joinThread(thread, nullptr);
    }
    check(stolen == 0 && woken == 20, "phone reports: a signal is for the thread that was waiting, and for no other");
    const uint32_t free = g.call("_dispatch_semaphore_create", {1});
    check(unknown == 0 && g.call("_dispatch_semaphore_signal", {free}) == 0 && g.call("_dispatch_semaphore_wait", {free, 0, 0}) == 0 &&
              g.call("_dispatch_semaphore_wait", {free, 0, 0}) == 0 && g.call("_dispatch_semaphore_wait", {free, 0, 0}) == 49,
          "phone reports: a signal tells whether it woke somebody, and the ones that nobody waits for are counted");
}

// "Fill the screen" makes a phone's screen longer, for today's phones. There is no such iPad.
void screens(const Check& check) {
    ::setenv("HVM_VIRTUAL_SCREEN_HEIGHT", "693", 1);
    ::setenv("HVM_SAFE_AREA", "44,0,34,0", 1);
    float shown[2][3];
    for (const bool tablet : {false, true}) {
        Game g(tablet ? "ipad" : "iphone", tablet);
        auto& u = UIKit::ui(g.x);
        if (tablet) { u.screenW = 768; u.screenH = 1024; u.scale = 1; }
        UIKit::applyGuestScreenEnv(g.x);
        shown[tablet][0] = u.screenW; shown[tablet][1] = u.screenH; shown[tablet][2] = u.safeTop;
    }
    ::unsetenv("HVM_VIRTUAL_SCREEN_HEIGHT");
    ::unsetenv("HVM_SAFE_AREA");
    check(shown[0][1] == 693 && shown[0][2] == 44 && shown[1][0] == 768 && shown[1][1] == 1024 && shown[1][2] == 0,
          "phone reports: an iPad game keeps an iPad's screen when the longer one is on");
}

// "Change a number" looks at all that a game has. What it asked for and never used stays unused, for each look at such a page
// takes 16 KB of the phone's memory for good.
void search(const Check& check) {
#if defined(__linux__)
    Memory::GuestArena mem;
    constexpr uint32_t kAt = 0x20000000, kSize = 64u << 20;
    mem.map(kAt, kSize, Memory::kProtRW);
    const uint32_t used[] = {kAt + 0x3000, kAt + (20u << 20) + 8, kAt + kSize - 8};
    for (const uint32_t at : used) mem.write<uint32_t>(at, 0x5A17C0DE);
    const long page = sysconf(_SC_PAGESIZE);
    const auto inMemory = [&] {
        std::vector<unsigned char> known(kSize / size_t(page));
        size_t n = 0;
        if (::mincore(mem.base() + kAt, kSize, known.data()) == 0) for (const auto k : known) n += k & 1;
        return n;
    };
    const size_t before = inMemory();
    size_t found = 0, looked = 0;
    for (uint64_t at = kAt; at < kAt + uint64_t(kSize);)
        at = mem.nextWritable(at, 256u << 10, [&](uint32_t, const uint8_t* bytes, uint32_t size, Memory::GuestArena::After) {
            looked += size;
            for (uint32_t i = 0; i + 4 <= size; i += 4) { uint32_t v; std::memcpy(&v, bytes + i, 4); found += v == 0x5A17C0DE; }
        });
    check(before > 0 && before < 200 && found == 3 && inMemory() == before && looked < (4u << 20), "phone reports: a search for a number takes no memory for what the game never used");
#endif
    const std::string note = memoryNote();
    check(note.find(" MB in use") != std::string::npos && note[0] != '0', "phone reports: the log says how much memory is in use");
}

// A game that waits for a thread which never gets done: the report says what that thread is doing.
void stalls(const Check& check) {
    std::string logged;
    std::mutex mu;
    ProcessConfig c = Game::config("stalls");
    c.log = [&](LogLevel, const std::string& m) { std::lock_guard<std::mutex> lk(mu); logged += m + "\n"; };
    Process p(std::move(c));
    const uint32_t code = p.heap().allocAligned(16384, 16384), stop = p.heap().allocZeroed(4);
    // int busy(volatile int* stop) { push {r4, lr}; bl spins; pop } and spins: while (!*stop);
    const uint32_t words[] = {0xE92D4010, 0xEB000001, 0xE8BD4010, 0xE12FFF1E, /* spins: */ 0xE92D4080, 0xE1A0700D, 0xE5901000, 0xE3510000, 0x0AFFFFFC, 0xE8BD4080, 0xE12FFF1E};
    for (size_t i = 0; i < std::size(words); ++i) p.mem().write<uint32_t>(code + uint32_t(i) * 4, words[i]);
    p.mem().protect(code, 16384, Memory::kProtRX);
    const uint32_t thread = p.startThread(code, stop, 64u << 10, false);
    GuestThread& m = p.mainThread();
    m.blockedObject = 0x10b36a00; m.blockedIn = "dispatch_semaphore_wait";
    m.blockedSinceMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    Process::StallWatch* w = Process::newStallWatch();
    p.checkStall(*w);
    const GuestThread* busy = p.findThread(thread);
    const uint64_t before = busy ? busy->cpu.insn_count.load() : 0;
    const bool runs = busy && until([&] { return busy->cpu.insn_count != before; });
    m.blockedSinceMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() - 6000;
    p.checkStall(*w);
    m.blockedIn = nullptr;
    p.mem().write<uint32_t>(stop, 1);
    const bool goesOn = p.joinThread(thread, nullptr);
    Process::deleteStallWatch(w);
    const size_t at = logged.find("backtrace (running):");
    char inSpins[16];
    std::snprintf(inSpins, sizeof inSpins, "0x%06x", (code + 0x10) >> 8);
    const bool said = logged.find("Stall: the main thread has waited 6.") != std::string::npos && logged.find(" s in dispatch_semaphore_wait (0x10b36a00)") != std::string::npos && at != std::string::npos &&
                      logged.find(inSpins, at) != std::string::npos;
    if (!said) std::printf("%s", logged.c_str());
    check(runs && said && goesOn, "phone reports: what a busy thread is doing while the game waits for it, and it goes on");
}

// A game closes by itself just as the player stops it: what the last report reads stays until it is written.
void closedWhileReporting(const Check& check) {
    std::atomic<bool> writing{false}, written{false};
    ProcessConfig c = Game::config("closed");
    c.log = [&](LogLevel, const std::string& m) {
        if (m.rfind("Snapshot: the player", 0) != 0) return;
        writing = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        written = true;
    };
    Process p(std::move(c));
    std::thread player;
    p.onBeforeInitializers([&](CPU::Cpu&) {
        player = std::thread([&] { p.logStopSnapshot("the player stopped the game"); });
        until([&] { return writing.load(); });
        throw std::runtime_error("the game ends here");
    });
    try { p.run(); } catch (...) {}
    const bool waited = writing && written;
    if (player.joinable()) player.join();
    check(waited, "phone reports: a game that ends waits for the report that the player's stop is writing");
}

// With no memory left the report itself can fail. The reason is known, the game's settings are written, and nothing escapes.
void withoutMemory(const Check& check) {
    std::string logged;
    ProcessConfig c = Game::config("memory");
    c.log = [&](LogLevel, const std::string& m) {
        logged += m + "\n";
        if (m.find("bad_alloc") != std::string::npos) throw std::bad_alloc();
    };
    Process p(std::move(c));
    bool closed = false, escaped = false;
    p.onExit([&] { closed = true; });
    p.onBeforeInitializers([](CPU::Cpu&) { throw std::bad_alloc(); });
    int code = 0;
    try { code = p.run(); } catch (...) { escaped = true; }
    check(p.crashBundle().find("hle-exception") != std::string::npos, "phone reports: and its report says what kind of end it was, also when the log had no room for it");
    check(!escaped && closed && code == -1 && p.crashed() && p.crashReport().find("bad_alloc") != std::string::npos && logged.find(" MB in use") != std::string::npos,
          "phone reports: a game that ran out of memory says so, and is closed in order");
}

// The same for a fault that names its reason, and for one in another thread: every line of the log fails here.
void withoutMemoryForTheLog(const Check& check) {
    for (const bool other : {false, true}) {
        bool full = false, closed = false, escaped = false;
        ProcessConfig c = Game::config("nolog");
        c.log = [&](LogLevel l, const std::string&) { if (full && l == LogLevel::Error) throw std::bad_alloc(); };
        Process p(std::move(c));
        p.onExit([&] { closed = true; });
        const uint32_t fails = p.defineFunction("fails", [](Ctx&) { throw std::runtime_error("no room for it"); });
        p.onBeforeInitializers([&](CPU::Cpu& cpu) {
            full = true;
            if (!other) { p.callGuest(cpu, fails, {}); return; }
            const uint32_t thread = p.startThread(fails, 0, 64u << 10, false);
            p.joinThread(thread, nullptr);
            until([&] { return p.stopping(); });
            throw ProcessExit(0, "stopping");   // there is no game here to go on with
        });
        int code = 0;
        try { code = p.run(); } catch (...) { escaped = true; }
        const std::string bundle = p.crashBundle();
        check(!escaped && closed && code == -1 && p.crashed() && p.crashReport().find("no room for it") != std::string::npos && p.crashReport().find("backtrace") != std::string::npos &&
                  bundle.find("no room for it") != std::string::npos,
              other ? "phone reports: also in another thread" : "phone reports: what is known about a crash is kept when the log fails, and the game is closed in order");
    }
}

// The player closes a game that has crashed already and only takes long to end. The crash is what counts, and not the wait.
void crashThenSlow(const Check& check) {
    Process p(Game::config("slow"));
    p.setLifecycleHandler([](Process::Lifecycle) {});
    p.onExit([&] {
        p.requestGracefulStop(0.05);
        until([&] { return p.stopping(); });
    });
    p.onBeforeInitializers([](CPU::Cpu&) { throw std::runtime_error("the real reason"); });
    p.run();
    check(p.crashed() && !p.closedLate() && p.crashReport().find("the real reason") != std::string::npos, "phone reports: a crash stays a crash when the game is closed while it ends");
}

// Writing down what the game said last can take long, and the player may close it meanwhile. That it crashed is known before.
void crashIsKnown(const Check& check) {
    for (const bool error : {false, true}) {
        Process* running = nullptr;
        std::string logged;
        bool known = false, early = false;
        ProcessConfig c = Game::config("known");
        c.log = [&](LogLevel level, const std::string& m) {
            if (level == LogLevel::GuestStdout && m.find("last words") != std::string::npos) known = running->crashed();
            logged += m + "\n";
        };
        Process p(std::move(c));
        running = &p;
        p.onBeforeInitializers([&](CPU::Cpu& cpu) {
            const uint32_t words = p.heap().allocZeroed(16);
            p.mem().copyIn(words, "last words", 11);
            p.callGuest(cpu, *p.lookupSymbol("_printf"), {words});
            early = p.crashed() || logged.find("last words") != std::string::npos;
            if (error) throw std::runtime_error("the reason");
            p.callGuest(cpu, 0x10, {});
        });
        p.run();
        const size_t words = logged.find("last words"), report = logged.find(error ? "HydrogenVM error: the reason" : "Crash: ");
        check(!early && known && words < report && report != std::string::npos && p.crashReport().find(error ? "the reason" : "0x000000") != std::string::npos,
              error ? "phone reports: the same with an error of the runtime" : "phone reports: that a game crashed is known before its last words are written down, and the report comes after them");
    }
}

// The other way round: its time to close was over, and an error comes after that. The player closed it, so it isn't shown to
// them as a crash; the log has it.
void slowThenError(const Check& check) {
    std::string logged;
    ProcessConfig c = Game::config("late");
    c.log = [&](LogLevel, const std::string& m) { logged += m + "\n"; };
    Process p(std::move(c));
    p.setLifecycleHandler([](Process::Lifecycle) {});
    p.onBeforeInitializers([&](CPU::Cpu&) {
        p.requestGracefulStop(0.05);
        until([&] { return p.closedLate() && p.stopping(); });
        throw std::runtime_error("much later");
    });
    p.run();
    check(p.closedLate() && p.crashReport().find("much later") == std::string::npos && logged.find("HydrogenVM error: much later") != std::string::npos,
          "phone reports: an error after the time to close was over is in the log, and no crash for the player");
}

// Two errors, in two threads: the report and everything that is sent with it are about the first one.
void twoErrors(const Check& check) {
    std::string logged;
    ProcessConfig c = Game::config("two");
    c.log = [&](LogLevel, const std::string& m) { logged += m + "\n"; };
    Process p(std::move(c));
    const uint32_t fails = p.defineFunction("fails", [](Ctx&) { throw std::runtime_error("the first one"); });
    std::string signature;
    p.onBeforeInitializers([&](CPU::Cpu&) {
        const uint32_t thread = p.startThread(fails, 0, 64u << 10, false);
        until([&] { return p.crashed() && p.stopping() && p.findThread(thread)->finished.load(); });   // joining it would end this one too
        signature = p.crashSignature();
        throw std::runtime_error("the second one");
    });
    p.run();
    const std::string bundle = p.crashBundle();
    check(p.crashReport().find("the first one") != std::string::npos && !signature.empty() && p.crashSignature() == signature &&
              bundle.find("the first one") != std::string::npos && bundle.find("hle-exception") == std::string::npos &&
              logged.find("HydrogenVM error: the second one") != std::string::npos,
          "phone reports: of two errors the first one is reported, with its own registers and signature");
}

// "error loading the texture" is all that a game says.
void missingPictures(const Check& check) {
    Game g("pictures");
    auto& r = ObjC::rt(g.p);
    const auto cls = r.getClass("UIImage");
    const auto name = [&](const char* s) { return uint32_t(Foundation::makeString(g.x, s)); };
    const uint32_t file = uint32_t(r.send(g.cpu, r.send(g.cpu, ObjC::id(cls), r.selAlloc), "initWithContentsOfFile:", {name("/nowhere/glow-hd.png")}));
    const uint32_t named = uint32_t(r.send(g.cpu, ObjC::id(cls), "imageNamed:", {name("sparkle")}));
    int found = 0;
    for (const auto& f : g.p.fileRing()) found += f.hostResult == ENOENT && (f.path == "/nowhere/glow-hd.png" || f.path == "sparkle");
    check(!file && !named && found >= 2, "phone reports: a picture that isn't there is among the files the game could not open");
}

} // namespace

int runPhoneReportTests(const Check& check) {
    stalls(check);
    closedWhileReporting(check);
    withoutMemory(check);
    withoutMemoryForTheLog(check);
    crashThenSlow(check);
    crashIsKnown(check);
    slowThenError(check);
    twoErrors(check);
    missingPictures(check);
    semaphores(check);
    screens(check);
    search(check);
    return 0;
}
