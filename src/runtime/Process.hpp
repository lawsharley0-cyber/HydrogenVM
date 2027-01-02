// HydrogenVM — one emulated iOS process: guest memory, CPU engine, loaded
// image, host-implemented system libraries, guest threads, logging.
#pragma once
#include "NumberRule.hpp"
#include "Corruptor.hpp"
#include "runtime/Session.hpp"
#include <deque>
#include "Abi.hpp"
#include "FrameHistogram.hpp"
#include "GuestClock.hpp"
#include "Heap.hpp"
#include "MissingApi.hpp"
#include "loader/Languages.hpp"
#include "loader/MachO.hpp"
#include "loader/Plist.hpp"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <typeindex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <sys/stat.h>

namespace Hydrogen::Runtime {

enum class LogLevel { Debug, Info, Warning, Error, GuestStdout, GuestStderr };

namespace HostGL { class Platform; }
class NumberFinder;
class NumberRules;
class PictureCatcher;
class Glitcher;
class ScreenEffects;
struct TlsBridge;
struct HttpClient;

// A game asks the phone to vibrate (or, Android, to stop).
struct Vibration {
    bool classic = false;            // iOS: the iPhone's one fixed buzz, kSystemSoundID_Vibrate
    std::vector<uint32_t> pattern;   // Android: wait, buzz, wait, buzz ... in milliseconds. Neither: stop
    int repeatFrom = -1;             // the pattern starts over here until it is stopped; -1: it plays once
};

// Something to show the player for a moment: a completed achievement, or a notice the game has Game Center show.
struct TrophyNews {
    std::string title, message;
    bool achievement = false;
};

struct ProcessConfig {
    std::string bundlePath;            // …/Foo.app
    std::string homePath;              // sandbox home (Documents/, Library/, tmp/ live here); default: bundle's parent
    // The app's own folder: it holds every game, its backups and its mods. Of what is in there a game reaches its own
    // home and program and nothing else (Process::fenced). Empty: no such limit.
    std::string containerPath;
    // Android game (runtime/android/Android.hpp): the native library to run, extracted from the
    // APK. bundlePath is then the folder the APK's assets/ were extracted to.
    std::string androidLib;
    // "Boot into Android": the folder with Android's own framework (classes.dex, resources.arsc, res/), which then runs the
    // app in bundlePath and those in androidApps instead of HydrogenVM's own android.* classes. Empty: just the game.
    std::string androidSystem;
    std::vector<std::string> androidApps;   // the player's games, for Android's home screen; its own apps are in androidSystem/apps
    std::string androidIntent;              // what to open in the app (Intent.toUri); empty: what its icon opens
    std::string androidNotices;             // a game that Android's home screen opened: the file its notifications go to (JavaNotices.cpp)
    // Android, frames read back from the GPU (no direct presentation): turn a landscape game's
    // frame to the portrait screen, as the app shows it. The bench keeps it landscape.
    bool rotateAndroidReadback = false;
    std::vector<std::string> extraArgs;
    std::function<void(LogLevel, const std::string&)> log;   // called from any thread
    bool stopOnMissingFunction = true; // false: log and return 0
    bool enableZombies = false;
    bool traceCalls = false;           // log every HLE call (very slow, for debugging)
    bool threadLiveness = false;       // opt-in one-second per-thread progress evidence
    bool loopbackNetwork = false;     // opt-in TCP/IPv4 diagnostics; only 127/8 and localhost
    // Per-game, experimental ("Unlock frame rate"): CADisplayLink callbacks every screen frame
    // whatever frameInterval / preferredFramesPerSecond the game asked for, and repeating
    // NSTimers of 1/50 s to 1/20 s (a timer-driven 30 fps game loop) every 1/60 s. A game that
    // ties its game speed to the frame count, rather than to elapsed time, runs faster with it.
    bool unlockFrameRate = false;
    // The player's choices on the game's page. Left alone, a game sees what it always saw: today's date, a phone in
    // English, an iPhone, no vibration motor and no Game Center.
    //
    // "Time machine": how far the game's date is from today, in seconds. Its clock runs on from there.
    int64_t clockShiftSeconds = 0;
    // "Language" (loader/Languages.hpp): "de", "pt-BR", "zh-Hans". Empty: English.
    std::string language;
    // "iPad version": a game made for iPhone and iPad starts as on an iPad.
    bool tabletVersion = false;
    // "Vibration": called from a guest thread. Null: the phone has no motor.
    std::function<void(const Vibration&)> vibrate;
    // "Trophies": where the achievements and scores that an iOS game hands over are kept (runtime/Trophies.hpp), for a
    // player who is signed in to Game Center under this name. Empty: nobody is signed in, and nothing is kept.
    std::string trophyFile, playerName;
    std::function<void(const TrophyNews&)> trophyNews;   // from a guest thread
    std::string blockCachePath; // optional Phase E1 persistent decoded-block cache file
    // Per-game "Higher resolution" (GPU only): the game's drawable is stored at up to this many times
    // the size it asks for (1 = off, 2, 3); runtime/gl/HostGL.cpp keeps the game unaware of it.
    int resolutionScale = 1;
    // With resolutionScale > 1: the display's short side in pixels. The factor stops at what the
    // display can show (a Retina game gets 2x on a 1179-pixel-wide iPhone, a 320x480 game 3x). 0: no limit.
    uint32_t displayShortSidePixels = 0;
    // Phone mode (bench only: hvm run --phone): behave like the iPhone where it differs from a
    // Linux host. No /proc or /sys, case-insensitive file lookups (APFS), and a guest memory
    // budget past which the game is closed (as iOS would). The CLI adds 16 KB host pages,
    // the GLES1-over-ES2 path and a container path that changes on every run.
    bool phoneMode = false;
    size_t hostPageSize = 0;             // 0: the host's own; 16384 to act like an iPhone
    uint64_t memoryBudgetBytes = 0;      // 0: none
    std::string pictureSwaps;              // the folder with the pictures that the player wants (runtime/gl/PictureCatcher.hpp)
    std::vector<NumberRule> numberRules;   // the player's rules for this game (runtime/NumberRules.hpp)
    bool internetAccess = false;      // per-game opt-in (player's "Allow internet" switch): real TCP/UDP and DNS
    // With internetAccess: guest TCP to port 443 goes through this (old game TLS in, modern TLS out).
    std::shared_ptr<TlsBridge> tlsBridge;
    // With internetAccess: Foundation downloads (NSURLConnection, NSURLSession, contents of a URL)
    // go through the host's HTTP stack (libc/HttpClient.hpp). Without one they stay offline.
    std::shared_ptr<HttpClient> httpClient;
    bool offlineClash = false;        // pinned client only: session-owned local NPC service
    std::map<uint16_t,uint16_t> loopbackPortOverrides; // explicit localhost-only service routing
    std::vector<std::string> loopbackAliases; // explicitly route these names to 127.0.0.1
    bool guestLibs = false;            // per-app switch: load dependent MH_DYLIBs into guest memory (default OFF)
    std::string guestLibDir;           // directory searched for guest MH_DYLIB files when guestLibs is true
    std::string systemVersion = "6.1"; // reported by UIDevice / sysctl
    std::string deviceModel = "iPhone5,2";
    uint32_t screenWidth = 320, screenHeight = 568;   // points
    float screenScale = 2.0f;
    // Called on the emulated main thread with each new frame (premultiplied
    // RGBA, screenWidth*scale x screenHeight*scale, portrait). Optional.
    std::function<void(const uint8_t* rgba, int width, int height)> present;
    // Called (from a guest thread) when the guest starts recording (true) and
    // when its last recording queue stops (false). The host captures the
    // microphone in between and hands samples to Process::pushMicrophone.
    std::function<void(bool on)> microphone;
    // OpenGL ES on the host GPU (runtime/gl/HostGL.hpp). Null: software rasterizer.
    std::shared_ptr<HostGL::Platform> hostGL;
    // Check glGetError after every forwarded GL call (as HVM_GL_DEBUG=1 does) and keep the
    // first errors with the call that raised them (glErrorLog). The guest still sees each
    // error from its own glGetError. Costs a driver round trip per call: for test runs.
    bool glTrace = false;
    // Session recording (runtime/Session.hpp): write the seed, start time and every input to
    // recordPath, or replay a recording from replayPath. At most one of the two.
    std::string recordPath, replayPath;
    std::string inputRecordingPath; // Optional input-only companion for public reports.
    bool detailedRecording = true; // CLI --record requests a detailed trace; the phone opts in per launch.
    // Safe-mode retry (C3): per-game fallback overrides and active fallback identifier.
    bool gles1Emulate = false;
    uint32_t maxTextureSize = 0;       // 0: default (4096)
    std::string safeModeFallback;
    // Progressive Real-Time Corruption Mode (off by default).
    CorruptionConfig corruption;
    // Audio: the platform pulls mixed sound from Process::mixer() (see audio/Audio.hpp).
};

// Input from the host (screen points, portrait orientation of the emulated device).
enum class TouchPhase { Began = 0, Moved = 1, Ended = 3, Cancelled = 4 };

class Process;
namespace Audio { class Mixer; }

// Darwin's thread-specific data: 256 slots for the system and frameworks, then 512 for
// pthread_key_create. They live in guest memory at the start of the thread's pthread block.
constexpr uint32_t kThreadSpecificSlots = 768;

struct GuestThread {
    explicit GuestThread(Process& p) : proc(p) {}
    Process& proc;
    CPU::Cpu cpu;
    uint32_t id = 0;
    uint32_t self = 0;            // guest pthread_t (address of a guest-side block)
    uint32_t stackBase = 0, stackSize = 0;
    uint32_t errnoAddr = 0;
    std::thread::native_handle_type host{};
    bool hostJoinable = false; // guarded by Process::threadsMu_; independent of guest detach
    std::atomic<std::thread::id> runsOn{};
    std::atomic<bool> finished{false};
    bool detached = false;
    bool pthreadExited = false;   // left via pthread_exit()
    uint32_t signalStack = 0, signalStackSize = 0;   // sigaltstack (Android): where handlers that ask for it run
    bool onSignalStack(uint32_t sp) const { return sp - signalStack - 1 < signalStackSize; }
    // Where a handler's frame starts: that stack's top, or below `sp` if the thread is on it already or has none.
    uint32_t handlerStack(uint32_t sp, bool wanted) const { return wanted && signalStackSize && !onSignalStack(sp) ? signalStack + signalStackSize : sp - 128; }
    uint32_t retval = 0;
    std::mutex m;
    std::condition_variable cv;
    // SJLJ exception unwinding (libc/Unwind.cpp): registered function contexts
    // (top of the list, and whether each registrant was Thumb code) and the
    // stack of exceptions currently being handled by catch blocks.
    uint32_t sjljTop = 0;
    std::unordered_map<uint32_t, bool> sjljThumb;
    std::vector<uint32_t> caughtExceptions;
    // What the thread is waiting in, for stall reports: set only inside waits (BlockedScope),
    // so running code pays nothing. `object` is the guest address or handle waited on and
    // `owner` the guest thread holding it (0 when that is not known).
    std::atomic<const char*> blockedIn{nullptr};
    std::atomic<uint32_t> blockedObject{0}, blockedOwner{0};
    std::atomic<int64_t> blockedSinceMs{0};
    std::atomic<const char*> role{nullptr};   // set by threads HydrogenVM starts ("audio render")
    void* objcState = nullptr;    // per-thread ObjC runtime data (autorelease pools)
    void (*objcStateFree)(void*) = nullptr;
    ~GuestThread() { if (objcState && objcStateFree) objcStateFree(objcState); }
};

// Marks the current guest thread as waiting in `what` (a string literal) for its lifetime.
// Nested scopes keep the outermost wait. Threads that are not guest threads are ignored.
struct BlockedScope {
    BlockedScope(Process& p, const char* what, uint32_t object = 0, uint32_t owner = 0);
    ~BlockedScope();
    void setOwner(uint32_t owner) { if (t_) t_->blockedOwner.store(owner, std::memory_order_relaxed); }
    BlockedScope(const BlockedScope&) = delete;
    BlockedScope& operator=(const BlockedScope&) = delete;
private:
    GuestThread* t_ = nullptr;
};

// Thrown by HLE functions to end the process (exit(), abort(), fatal errors).
struct ProcessExit : std::runtime_error {
    int code;
    explicit ProcessExit(int c, const std::string& why = "process exited") : std::runtime_error(why), code(c) {}
};

// Thrown for a call to an import nobody implemented (when stopOnMissingFunction).
struct MissingFunction : std::runtime_error { using std::runtime_error::runtime_error; };

class Process {
public:
    explicit Process(ProcessConfig cfg);
    ~Process();
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    // Load the app's executable, bind imports, register ObjC metadata.
    void load();
    // Run the app on the calling host thread until it exits or crashes.
    // Returns the exit code (or -1 after a crash; see crashReport()).
    int run();
    // From any thread: stop all guest threads soon.
    void requestStop();

    // App lifecycle, from any host thread (the iOS app calls these when the user leaves a
    // game or HydrogenVM goes to the background). UIKit delivers the matching delegate
    // calls and notifications on the guest's main thread, so the game can save.
    //  * requestGracefulStop: resign active -> enter background -> will terminate, flush
    //    NSUserDefaults and stdio, then stop. Forces requestStop() after `timeout` seconds.
    //  * enterBackground: resign active -> enter background (game saves), then the guest is
    //    paused: main thread parked, other guest threads suspended, audio silenced.
    //  * enterForeground: resume, then will-enter-foreground -> did-become-active.
    enum class Lifecycle { Background, Foreground, Terminate };
    //
    // The handler is installed once the app can take these events (UIKit: when launching is done).
    // Before that, a background request is kept and delivered on installation, and a stop closes
    // the app at once: it is still loading, so there is nothing to save.
    void setLifecycleHandler(std::function<void(Lifecycle)> h);
    // Logs a "Snapshot:" of what every thread is waiting on (see StallReport.cpp); requestGracefulStop does this first.
    void logStopSnapshot(const char* why);
    void requestGracefulStop(double timeout = 5.0);
    void enterBackground();
    void enterForeground();
    bool backgrounded() const { return backgrounded_.load(); }
    bool backgroundRequested() const { return backgroundRequested_.load(); }
    bool gracefulStopRequested() const { return gracefulStop_.load(); }
    // UIKit marks this immediately before willTerminate. Keep guest execution
    // available for the delegate/save flush, but suppress automatic callbacks.
    void beginTermination() { terminating_.store(true); }
    // The guest's main thread has taken the stop request (its lifecycle handler started running).
    void noteStopDelivered() { stopDelivered_.store(true); }
    bool stopDelivered() const { return stopDelivered_.load(); }
    // The player closed the game, and it didn't end by itself in time. crashed() is true then, with a report for whoever
    // wants to know. For the player it was no crash: they wanted it closed, and it is.
    bool closedLate() const { return closedLate_.load(); }
    uint64_t mainThreadInstructions() const;   // retired by the main thread, for progress checks
    bool terminating() const { return terminating_.load(); }
    // Used by the lifecycle handler while the app is in the background (parks the caller).
    void waitWhileBackgrounded();
    // From any host thread, with the app in the background: does `work` on the parked main thread. Nothing of the game
    // moves then, so it may look at everything that belongs to the game. Waits until that is done. False: it was not done,
    // as the game went on, was closed, or didn't come to rest in `timeout` seconds.
    bool whilePaused(std::function<void()> work, double timeout = 10.0);
    void setBackgrounded(bool b);
    // Parks every guest thread except the caller while the app is in the background, and lets them
    // run again when destroyed. A game's own threads would otherwise keep drawing and using the CPU.
    class OtherThreadsPaused {
    public:
        explicit OtherThreadsPaused(Process& p);
        ~OtherThreadsPaused();
        OtherThreadsPaused(const OtherThreadsPaused&) = delete;
        OtherThreadsPaused& operator=(const OtherThreadsPaused&) = delete;
        // They run none of the game's code. But one that was inside a function of ours when it was told to stop goes on
        // until that returns, and may be changing a list right now. True as soon as each of them stands still or only waits
        // (Rest.hpp), and none can go on until this object is gone. False if one doesn't in so many seconds: then nothing
        // that belongs to them may be looked at.
        bool atRest(double within);
    private:
        void pauseOthers();   // all that aren't yet
        Process& p_;
        CPU::Cpu& self_;
        bool holdsStill_ = false;
        std::vector<GuestThread*> paused_;
    };
    // Everything the app plays is mixed here; the platform renders it on its
    // audio thread through mixerPtr() (safe to keep after the Process ends).
    Audio::Mixer& mixer() { return *mixer_; }
    std::shared_ptr<Audio::Mixer> mixerPtr() const { return mixer_; }
    bool stopping() const { return engine_->stopRequested(); }
    // glTrace: the first distinct GL errors ("glTexImage2D(...) -> 0x0500 [main]"), bounded.
    // Kept once per key (call, error and context), with the first occurrence's details.
    void noteGLError(const std::string& key, std::string line) {
        std::lock_guard<std::mutex> lk(glErrorMu_);
        if (glErrorLines_.size() >= 48) return;
        for (const auto& [k, l] : glErrorLines_) if (k == key) return;
        glErrorLines_.emplace_back(key, std::move(line));
    }
    std::vector<std::string> glErrorLog() const {
        std::lock_guard<std::mutex> lk(glErrorMu_);
        std::vector<std::string> out;
        for (const auto& [k, l] : glErrorLines_) out.push_back(l);
        return out;
    }

    // ---- performance counters (read any time; reported by `hvm --report`)
    struct Perf {
        std::atomic<uint64_t> frames{0};          // frame hooks run (60 Hz main run loop)
        std::atomic<uint64_t> framesPresented{0}; // frames that changed and were composited
        // Every frame the game finished and handed over (eglSwapBuffers, presentRenderbuffer),
        // shown or not: how far the game has got, for session replay (runtime/Session.hpp).
        std::atomic<uint64_t> gameSwaps{0};
        std::atomic<uint64_t> offscreenPresents{0}; // GL frames presented to a layer the screen doesn't show
        // glTrace only: GL errors raised, draw calls, and presented frames that drew nothing.
        std::atomic<uint64_t> glErrors{0}, glDraws{0}, glPresents{0}, glEmptyPresents{0}, glLastFrameDraws{0};
        std::atomic<uint64_t> faultsToApp{0};     // bad accesses handed to the app's signal handler
        std::atomic<uint64_t> frameNs{0};         // host time inside frame hooks (input, links, layout, display, composite)
        std::atomic<uint64_t> compositeNs{0};     // of which compositing
        std::atomic<uint64_t> presentWaitNs{0};   // time GL presents waited so as not to outrun the display
        // Every GL present the guest made, and the time the host took to take each frame
        // (on iOS the driver can block here until the GPU has a drawable free).
        std::atomic<uint64_t> presentCalls{0}, presentCallNs{0};
        std::atomic<uint64_t> maxFrameNs{0};
        std::atomic<uint64_t> slowFrames{0};      // frame hooks over 16.7 ms
        // ~0 until the first presented frame. 0 ns is a real measurement.
        std::atomic<uint64_t> timeToFirstFrameNs{~uint64_t{0}};
        FrameHistogram frameTimes;
        // Set when this process object starts, before load() and run().
        std::chrono::steady_clock::time_point origin{std::chrono::steady_clock::now()};

        // Same updates the frame hook used to do inline, plus one bounded histogram sample.
        void recordFrame(uint64_t ns) noexcept {
            frames++;
            frameNs += ns;
            if (ns > 16'700'000) slowFrames++;
            uint64_t m = maxFrameNs.load();
            while (ns > m && !maxFrameNs.compare_exchange_weak(m, ns)) {}
            frameTimes.add(ns);
        }
        // Clock read only until the first presented frame is recorded.
        void notePresented() noexcept {
            framesPresented++;
            if (timeToFirstFrameNs.load(std::memory_order_relaxed) != ~uint64_t{0}) return;
            const auto delta = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - origin);
            const uint64_t since = delta.count() > 0 ? uint64_t(delta.count()) : 0;
            uint64_t expected = ~uint64_t{0};
            timeToFirstFrameNs.compare_exchange_strong(expected, since);
        }
        // Test seam: `sinceStartNs` is nanoseconds since `origin`. The first call wins.
        void notePresentedAt(uint64_t sinceStartNs) noexcept {
            framesPresented++;
            uint64_t expected = ~uint64_t{0};
            timeToFirstFrameNs.compare_exchange_strong(expected, sinceStartNs);
        }
    };
    Perf& perf() { return perf_; }
    // Guest instructions retired by every thread so far (approximate while running).
    uint64_t guestInstructions();

    // ---- microphone: the host pushes mono samples at its own rate; recording
    // queues pull them at theirs (silence when nothing has been captured).
    void pushMicrophone(const float* mono, size_t frames, double rate);
    void pullMicrophone(float* out, size_t frames, double rate);
    void microphoneUser(bool start);   // count of running recording queues

    // ---- guest file open history ring (~32 entries)
    struct FileRecord {
        uint64_t handle = 0;
        std::string path;
        std::string api;
        int hostResult = 0;
        int64_t size = -1;
        int64_t bytesRead = 0;
        bool isOpen = true;
    };
    uint64_t recordFileOpen(const std::string& path, const std::string& api, int hostResult, int64_t size, int64_t bytesRead = 0, bool isOpen = true);
    void updateFileRead(uint64_t handle, int64_t bytesRead);
    void recordFileClose(uint64_t handle);
    std::vector<FileRecord> fileRing() const;

    // ---- results
    bool crashed() const { return crashed_; }
    const std::string& crashReport() const { return crashReport_; }
    // Crash-report helpers: the instruction at a pc (0 if unmapped), and the "last host
    // calls" / "likely cause" lines for the crashing thread.
    uint32_t insn32At(uint32_t pc, bool thumb) const;
    std::string crashClues(CPU::Exit why, uint32_t insn, bool thumb) const;
    std::string crashBundle();
    // Each thread's (finished ones included, so a crashed worker stays) last `perThread` host calls as a JSON array, oldest first (T2c). Safe while threads run.
    std::string callRingJson(size_t perThread);
    // Bounded, read-only allocator/host samples. Event must be an internal constant.
    void recordMemorySample(const char* event);
    // Runtime memory sampling is opt-in: HVM_MEMORY_DIAG must be set in the launching environment.
    static bool memoryDiagEnabled() { return std::getenv("HVM_MEMORY_DIAG") != nullptr; }
    std::string memorySamplesJson() const;
    void recordThreadLiveness(const char* event);
    // Stall reports: called once a second by the run's watcher. When the main thread has
    // waited 5 s (or no frame has been presented for 20 s), logs "Stall: ..." with every
    // thread's state, who holds what each waiter needs, and the waiters' backtraces.
    struct StallWatch;
    // With `snapshot` (a reason such as "the player stopped the game"), logs "Snapshot: ..." with
    // the same thread table right away, whatever the threads are doing.
    void checkStall(StallWatch& w, const char* snapshot = nullptr);
    // Called 50 times a second by the watcher: notes where the main thread is (its pc, or the
    // app's call site while it is inside HydrogenVM), so a stall or snapshot can say where a
    // busy main thread spends its time ("main's time in the last 10 s: 41% Game::Load ...").
    void sampleMain(StallWatch& w);
    std::mutex stallMu_;                 // held while a stop snapshot is made
    StallWatch* stallWatch_ = nullptr;   // the running watcher's state, for stop snapshots
    static StallWatch* newStallWatch();
    static void deleteStallWatch(StallWatch* w);
    GuestThread* currentThreadIfGuest();
    std::string activeHostCalls() const;   // host functions this thread is inside, innermost first
    std::string threadLivenessJson() const;
    const std::string& crashSignature() const { return crashSignature_; }
    std::vector<std::string> missingSymbols() const;
    // Imports bound to "missing" stubs at load (functions), in file order — the static gap list.
    const std::vector<std::string>& unimplementedImports() const { return unimplementedImports_; }
    // Lazily created guest objects/buffers that must not outlive this process. HLE code
    // must never cache guest addresses in C++ statics: the iOS app runs one Process per
    // launch, and a static would hand the next launch an address from the previous one.
    //   static const char key = 0; uint32_t& v = x.proc.processSlot(&key); if (!v) v = ...;
    uint32_t& processSlot(const void* key);
    uint32_t& threadSlot(const void* key);   // per guest thread (strtok, inet_ntoa, asctime buffers)
    int exitCode() const { return exitCode_; }

    // ---- subsystems
    const ProcessConfig& config() const { return cfg_; }
    Memory::GuestArena& mem() { return *mem_; }
    CPU::Engine& engine() { return *engine_; }
    Heap& heap() { return *heap_; }
    const Loader::Image& image() const { return image_; }
    const std::vector<Loader::Image>& guestDylibs() const { return guestDylibs_; }
    std::optional<uint32_t> guestExports(const std::string& symbol) const;
    const std::unordered_map<std::string, uint32_t>& guestExports() const { return guestExports_; }
    const Plist::Value* infoPlist() const { return infoPlist_.get(); }
    bool isAndroid() const { return !cfg_.androidLib.empty(); }
    // Replaces the app's Info.plist (tests use it to stand in for an installed app).
    void setInfoPlist(Plist::ValuePtr info) { infoPlist_ = std::move(info); }
    // An iPad: for a game made for nothing else, or when the player wants the iPad version of one made for both.
    bool tablet() const;
    // What the names of files and Info.plist keys for this device end in.
    const char* deviceSuffix() const { return tablet() ? "~ipad" : "~iphone"; }
    // The language and region the game's phone is set to.
    const Loader::PhoneLanguage& phoneLanguage() const { return phoneLanguage_; }
    void vibrate(const Vibration& v);
    // The major version of the iOS SDK the app was built with: DTSDKName "iphoneos3.1" -> 3.
    // 0 when Info.plist does not say. Old SDKs get some of the behaviour iOS kept for them.
    int linkedSdkMajor() const;

    // Type-indexed services (ObjC runtime, Foundation state, ...).
    template <typename T> T& service() {
        std::lock_guard<std::mutex> lk(servicesMu_);
        auto& p = services_[std::type_index(typeid(T))];
        if (!p) p = std::make_shared<T>(*this);
        return *static_cast<T*>(p.get());
    }

    // ---- symbols
    using HostFn = std::function<void(Ctx&)>;
    uint32_t defineFunction(const std::string& name, HostFn fn);
    template <auto F> uint32_t def(const std::string& name) {
        return defineFunction(name, [](Ctx& x) { callWrapped<F>(x); });
    }
    void defineData(const std::string& name, uint32_t addr);
    // Allocate `size` bytes of zeroed guest data and export it as `name`.
    uint32_t defineDataBlock(const std::string& name, uint32_t size);
    std::optional<uint32_t> lookupSymbol(const std::string& name) const;
    // A copy of every host-registered symbol and its guest address (taken under the lock).
    std::vector<std::pair<std::string, uint32_t>> symbolTable() const;
    // Import resolution may create placeholders; dynamic lookup only resolves
    // explicitly recognized constants. Return 0 to decline either request.
    enum class MissingSymbolMode { Import, DynamicLookup };
    using MissingSymbolResolver = std::function<uint32_t(const std::string&, MissingSymbolMode)>;
    void addMissingSymbolResolver(MissingSymbolResolver fn);
    // `mode` says who is asking: dlsym (the default), or the loader binding an app's import.
    uint32_t resolveMissingSymbol(const std::string& name, MissingSymbolMode mode = MissingSymbolMode::DynamicLookup);
    // Register a host function without exporting a symbol (method IMPs, …).
    uint32_t registerHostFunction(const std::string& debugName, HostFn fn);

    // Calls `fn` on every registration of a module; used by service objects
    // that need the process fully constructed.
    void onLoaded(std::function<void()> fn) { loadedHooks_.push_back(std::move(fn)); }
    // Called on the main thread before the image's initializers run (ObjC +load).
    void onBeforeInitializers(std::function<void(CPU::Cpu&)> fn) { preInitHooks_.push_back(std::move(fn)); }
    // Host-side cleanup when run() finishes (flush preferences, ...).
    void onExit(std::function<void()> fn) { exitHooks_.push_back(std::move(fn)); }
    // Consulted when a host function throws: returns true if it turned the
    // error into a guest exception that the app catches (Foundation installs
    // one that raises NSExceptions for Cocoa-style errors).
    void setHostErrorHook(std::function<bool(Ctx&, const std::exception&)> fn) { hostErrorHook_ = std::move(fn); }

    // ---- calling guest code
    uint64_t callGuest(CPU::Cpu& cpu, uint32_t fn, std::initializer_list<uint32_t> args) {
        return engine_->callGuest(cpu, fn, args);
    }
    uint64_t callGuest(CPU::Cpu& cpu, uint32_t fn, const std::vector<uint32_t>& args) {
        return engine_->callGuest(cpu, fn, args.data(), args.size());
    }

    // ---- threads
    GuestThread& currentThread();
    // True when the calling host thread is bound to this Process as its main
    // thread or one of its guest threads. currentThread() maps any other host
    // thread to main; per-thread runtime state must not follow that fallback.
    bool isGuestBoundThread() const;
    // For RestScope, about the calling thread.
    static GuestThread* beginRest() noexcept;
    static void endRest(GuestThread& t) noexcept;
    uint64_t identity() const { return identity_; }
    // True while a Process with this identity exists. Identities come from a
    // monotonic counter and are never reused within one host process.
    static bool isLiveIdentity(uint64_t identity);
    GuestThread* findThread(uint32_t self);
    GuestThread* findThreadById(uint32_t id);
    std::vector<uint32_t> liveThreadIds();   // ids of the main thread and all running threads
    // One line per guest thread that has not finished: its id, the host function it is
    // inside (if any) and its last few host calls, oldest first. Empty when none is running.
    // For teardown diagnostics; safe to call from any thread.
    std::string describeRunningThreads();
    // Start a guest thread running fn(arg). Returns the guest pthread_t.
    uint32_t startThread(uint32_t fn, uint32_t arg, uint32_t stackSize, bool detached, uint32_t stackAddr = 0);
    /// Test seam: the next `count` host-thread creations (process-wide) fail, to exercise startThread cleanup.
    static void failNextHostThreadSpawns(int count);
    static void failNextHostThreadAttrInits(int count);   // test seam: pthread_attr_init returns ENOMEM
    // Test seam: the guest stack of the last thread whose host thread could not start
    // (base, size), recorded after it was released. Read without threadsMu_.
    std::pair<uint32_t, uint32_t> lastFailedSpawnStack() const { return {failedSpawnBase_.load(), failedSpawnSize_.load()}; }
    // Test seam: the guest stack of the thread whose host thread is being created right now.
    std::pair<uint32_t, uint32_t> spawningStack() const { return {spawningBase_.load(), spawningSize_.load()}; }
    bool joinThread(uint32_t self, uint32_t* retval);
    void detachThread(uint32_t self);
    GuestThread& mainThread() { return *mainThread_; }

    // ---- exit
    [[noreturn]] void exit(int code, const std::string& why = {});
    void addAtExit(uint32_t fn, uint32_t arg, bool hasArg);
    void runAtExitHandlers(CPU::Cpu& cpu);

    // ---- guest memory helpers
    std::string readCString(uint32_t addr, size_t max = 1u << 20) const;
    uint32_t allocCString(const std::string& s);           // heap, caller frees
    uint32_t internCString(const std::string& s);          // never freed, deduplicated
    uint32_t allocStatic(uint32_t size, uint32_t align = 16);   // never freed

    // ---- paths
    const std::string& bundlePath() const { return cfg_.bundlePath; }
    const std::string& homePath() const { return homePath_; }
    const std::string& executablePath() const { return executablePath_; }

    const std::string& guestHomePath() const { return guestHomePath_; }
    // The guest's working directory, as a guest path. An iOS app starts in "/", so a
    // relative path such as "var/mobile/Applications/.../Game.app/data.bin" (some engines
    // drop the leading slash when they join paths) names a file in the app.
    std::string guestCwd() const { std::lock_guard<std::mutex> lk(cwdMu_); return guestCwd_; }
    void setGuestCwd(std::string cwd) { std::lock_guard<std::mutex> lk(cwdMu_); guestCwd_ = std::move(cwd); cwdSetByApp_ = guestCwd_ != "/"; }
    // chdir: 0 or an errno. It is the folder that is kept, not the way to it: a link on the way can lead elsewhere later.
    int changeFolder(const std::string& path);
    // A guest path made absolute against the working directory (unchanged when already absolute).
    std::string absoluteGuestPath(const std::string& path) const;
    const std::string& guestBundlePath() const { return guestBundlePath_; }
    const std::string& guestExecutablePath() const { return guestExecutablePath_; }

    // Where a path the game names is on the host, already `fenced`.
    std::string hostPath(const std::string& guestPath) const;
    // `host`, or a path that nothing can exist at if it leads to a part of the app's own folder that isn't this game's.
    // For a file HydrogenVM opens itself, in the game's folders or under a name the game gives. Ask right before each
    // use, about the very path that is used, and keep the path itself, not the answer.
    std::string fenced(const std::string& host) const { return fenced(host, false); }
    // hostPath for a call about the name itself, not about what is behind it: a link at the end isn't followed, so a game
    // can look at its own link and take it away, wherever that leads. `change`: to make, replace, move or remove what is
    // there. Then not for its home and its program's folder themselves, as on iOS. With a link to another game's folder
    // in their place, that one would be this game's own at the next start.
    std::string hostEntry(const std::string& guestPath, bool change = false) const;
    // Whether that is the game's home itself.
    bool isHome(const std::string& host) const { return isRoot(host, Zone::Home); }
    // Both `fenced`. A folder with those above it; true if it is there. A file, whole or not at all.
    bool makeFolder(const std::string& host) const;
    bool writeFile(const std::string& host, std::string_view bytes) const;
    // What a link at host path `link` says to lead to `target`, a path as the game names it. An absolute one is kept
    // relative to the link, so that it still leads there when iOS moves the app's folder or the player's save is copied.
    std::string linkTarget(const std::string& target, const std::string& link) const;
    // The other way round: what the game said that the link leads to, a full path or a relative one. "" if it isn't a link.
    std::string linkDestination(const std::string& link, std::error_code& why) const;
    // lstat for a game. The size of a link is the length of what readlink answers.
    int lookAt(const std::string& guestPath, struct ::stat& out) const;
    // Phone mode: a host path that doesn't exist, resolved the way APFS would (case-insensitive,
    // component by component, within the bundle or the home). Otherwise the path unchanged.
    std::string phoneCaseFold(const std::string& host) const;
    // Android: a stand-in for Linux's /proc (runtime/android/ProcFs.cpp). Given a normalized guest
    // path under /proc, returns the host file or folder that answers for it.
    std::function<std::string(const std::string&)> procPath;
    // Android: the files under /system that the engine has itself (runtime/android/SystemFonts.cpp); "" for others.
    std::function<std::string(const std::string&)> systemPath;
    std::string guestPath(const std::string& hostPath) const;

    // ---- logging / diagnostics
    void log(LogLevel lvl, const std::string& msg) const;
    void logf(LogLevel lvl, const char* fmt, ...) const __attribute__((format(printf, 3, 4)));
    void reportMissing(const std::string& what);   // logs once per name
    // A host function answered with a made-up default because it does not handle what the app
    // asked for (an unknown property ID, sysctl name, ...). Not a missing function and not a
    // taint, but the most common silent wrong value: logged once per text as "Defaulted: ...
    // (from <caller>)" and kept with counts and the first caller for the run report.
    void reportDefaulted(const std::string& what);
    const MissingApiLog& defaultedApis() const { return defaultedApis_; }
    size_t missingCount() { std::lock_guard<std::mutex> lk(missingMu_); return missing_.size(); }
    // Every call to a missing or approximated API with its count, caller and first backtrace (T2a, #257).
    const MissingApiLog& missingApis() const { return missingApis_; }
    // True from the first such call on: a clean exit from a tainted run is not a compatibility pass.
    bool tainted() const { return missingApis_.tainted(); }
    std::string describeAddress(uint32_t addr) const;
    std::string hleFunctionName(uint32_t index) const;
    // The host function currently bound to an exported symbol (null if none / not host code).
    // Used to chain a new implementation in front of an existing one.
    std::function<void(CPU::Cpu&)> hostFunctionFor(const std::string& symbol) const;
    std::string backtrace(const CPU::Cpu& c, int maxFrames = 24) const;

    // ---- host input (any thread); UIKit installs the handler
    void injectTouch(TouchPhase phase, float x, float y, uint32_t fingerId) {
        if (!touchHandler_) return;
        noteInput(SessionEvent::input(SessionEvent::Kind::Touch, int(phase), fingerId, x, y));
        if (phase != TouchPhase::Moved) lastTouchNs_ = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        touchHandler_(phase, x, y, fingerId);
    }
    // When a finger last came down or went up, by the phone's own clock.
    int64_t lastTouchNs() const { return lastTouchNs_.load(std::memory_order_relaxed); }
    void setAcceleration(float x, float y, float z) {
        if (!accelHandler_) return;
        noteInput(SessionEvent::input(SessionEvent::Kind::Accel, 0, 0, x, y, z));
        accelHandler_(x, y, z);
    }
    void injectKey(int32_t keyCode, bool down) {
        if (keyHandler_) keyHandler_(keyCode, down);
    }
    void injectJoystick(float lx, float ly, float rx, float ry, float hatX, float hatY) {
        if (joystickHandler_) joystickHandler_(lx, ly, rx, ry, hatX, hatY);
    }
    bool acceptsTouches() const { return bool(touchHandler_); }
    // Session recording and replay (runtime/Session.hpp): the seed every random source draws
    // from and the wall clock the guest sees go through here.
    Session& session() { return session_; }
    const Session& session() const { return session_; }
    uint64_t entropy() { return session_.entropy(); }
    int64_t wallNowNs() const { return session_.wallNowNs(); }
    // Slow motion (0.5) and fast forward (2): how fast time goes by for the game (GuestClock.hpp), and with it its music.
    // From any thread. Fast forward takes back speed where the phone can't keep up. A recording notes how fast the game really
    // went, and its replay goes by that and by nothing else: false then, unless it comes from there.
    bool setSpeed(double times, bool fromRecording = false);
    double wantedSpeed() const { return governor_.wanted(); }
    void noteTick() { if (governor_.wanted() > 1) noteFrame(true); if (numbersHeld.load(std::memory_order_relaxed)) keepNumbers(); if (corruptor_ && corruptor_->enabled()) corruptor_->tick(*this); }     // a turn of a loop that runs at 60 Hz
    void noteShown() { if (governor_.wanted() > 1) noteFrame(false); if (numbersHeld.load(std::memory_order_relaxed)) keepNumbers(); if (corruptor_ && corruptor_->enabled()) corruptor_->tick(*this); }   // the game showed a picture
    // "Change a number": coins, lives, whatever the player sees (runtime/NumberFinder.hpp).
    NumberFinder& numbers() { return *numbers_; }
    ScreenEffects& effects() { return *effects_; }     // over the finished picture (runtime/gl/ScreenEffect.hpp)
    PictureCatcher& pictures() { return *pictures_; }   // "Catch pictures" (runtime/gl/PictureCatcher.hpp)
    NumberRules& rules() { return *rules_; }   // "Rule hunter" (runtime/NumberRules.hpp)
    Corruptor& corruptor() { return *corruptor_; }
    Glitcher& glitcher() { return *glitcher_; }   // Corruption Mode, of what is drawn (runtime/gl/Glitch.hpp)
    const Corruptor& corruptor() const { return *corruptor_; }
    std::atomic<bool> numbersHeld{false};   // one of them has to stay what it is
    // The processor time used so far, for clock(). Games measure their frames with it, so it goes by the speed too.
    uint64_t processorMicros();
    uint64_t sessionMs() const;
    uint64_t sessionSwaps() const;
    uint64_t sessionHooks() const;
    void recordFrameCheckpoint(uint64_t frameHash);
    void recordFrameCheckpoint(const uint8_t* rgba, int w, int h);
    // Stamps an input event with the time and frame count and records it (when recording).
    void noteInput(SessionEvent e);
    void setTouchHandler(std::function<void(TouchPhase, float, float, uint32_t)> h) { touchHandler_ = std::move(h); }
    void setAccelerationHandler(std::function<void(float, float, float)> h) { accelHandler_ = std::move(h); }
    void setKeyHandler(std::function<void(int32_t, bool)> h) { keyHandler_ = std::move(h); }
    void setJoystickHandler(std::function<void(float, float, float, float, float, float)> h) { joystickHandler_ = std::move(h); }
    // Screen actually used by the app (UIKit picks 3.5" vs 4" from the bundle).
    void setScreenSize(uint32_t w, uint32_t h) { cfg_.screenWidth = w; cfg_.screenHeight = h; }

    // Guest process environment.
    uint32_t argc() const { return argc_; }
    uint32_t argvAddr() const { return argv_; }
    uint32_t envpAddr() const { return envp_; }
    uint32_t appleAddr() const { return apple_; }
    std::string getenv(const std::string& name) const;
    uint32_t getenvAddr(const std::string& name) const;   // guest pointer or 0
    void setenv(const std::string& name, const std::string& value);
    // The stand-in bound to an import nothing provides (public for tests).
    uint32_t makeMissingStub(const std::string& name);

private:
    void loadGuestDylibs();
    void unmapGuestDylibs();
    void bindImports();
    void bindImageImports(const Loader::Image& img, std::vector<std::string>& missingFns, std::unordered_map<std::string, uint32_t>& cache);
    uint32_t resolveImport(const Loader::BindRecord& b);
    void setupMainThread();
    void setupEnvironment();
    void loadAndroid();
    void initThreadState(GuestThread& t, uint32_t stackSize, uint32_t stackAddr = 0);
    void threadMain(GuestThread* t, uint32_t fn, uint32_t arg);
    void joinHostThreads(bool includeRunning);
    void finishCrash(const CPU::Cpu& c, CPU::Exit e);
    /// `c`: the registers when it happened.
    std::string describeCrash(const CPU::Cpu& c, CPU::Exit why);

    ProcessConfig cfg_;
    Loader::PhoneLanguage phoneLanguage_;
    const uint64_t identity_; // distinguishes stale host TLS from a different/reused Process
    // Registers identity_ as live for exactly the lifetime of this Process,
    // including a constructor that throws after this member is built.
    struct LiveIdentity {
        explicit LiveIdentity(uint64_t id);
        ~LiveIdentity();
        LiveIdentity(const LiveIdentity&) = delete;
        LiveIdentity& operator=(const LiveIdentity&) = delete;
        const uint64_t id;
    };
    LiveIdentity liveIdentity_{identity_};
    std::unique_ptr<Memory::GuestArena> mem_;
    std::unique_ptr<CPU::Engine> engine_;
    std::unique_ptr<Heap> heap_;
    Loader::Image image_;
    std::vector<Loader::Image> guestDylibs_;
    std::unordered_map<std::string, uint32_t> guestExports_;
    Plist::ValuePtr infoPlist_;
    std::string mapPath(const std::string& guestPath) const;   // hostPath before `fenced`
    std::string foldParents(const std::string& path, bool onlyFolders) const;
    std::string gameName(const std::string& realPath) const;   // guestPath of one without links in it
    enum class Zone { Outside, App, Own, Home };   // of the app's folder: not this game's, this game's, its home itself
    void findPlaces();
    std::string fenced(const std::string& host, bool entry) const;
    bool isRoot(const std::string& host, Zone zone) const;   // its home itself, or (Own) its program's folder
    struct Place { uint64_t device, file; Zone zone; };
    std::vector<Place> places_;   // the game's own folders and the app's; empty without a containerPath
    std::string homePath_, executablePath_;
    std::string guestHomePath_, guestBundlePath_, guestExecutablePath_;
    mutable std::mutex cwdMu_;
    std::string guestCwd_ = "/";
    bool cwdSetByApp_ = false;

    std::unordered_map<std::string, uint32_t> symbols_;
    std::vector<MissingSymbolResolver> missingResolvers_;
    mutable std::mutex symMu_;
    std::mutex resolutionMu_;
    std::unordered_map<std::type_index, std::shared_ptr<void>> services_;
    std::mutex servicesMu_;
    std::vector<std::function<void()>> loadedHooks_;
    std::vector<std::function<void(CPU::Cpu&)>> preInitHooks_;
    std::vector<std::function<void()>> exitHooks_;

    // threads
    std::unique_ptr<GuestThread> mainThreadOwner_;
    // Until this goes, waits may ask the GuestThreads (beginRest). It goes before them, also when the constructor throws.
    struct WithThreads {
        uint64_t id = 0;
        void begin(uint64_t identity);
        void end();
        ~WithThreads() { end(); }
    } withThreads_;
    GuestThread* mainThread_ = nullptr;
    std::unordered_map<uint32_t, std::unique_ptr<GuestThread>> threads_;
    std::vector<std::string> unimplementedImports_;
    std::function<void(Lifecycle)> lifecycleHandler_;   // guarded by lifecycleHandlerMu_: set by the guest's main thread, used by host threads
    std::mutex lifecycleHandlerMu_;
    std::function<void(Lifecycle)> lifecycleHandler();   // a copy; empty while the app is still loading
    struct Liveness { std::mutex mu; bool alive = true; };
    std::shared_ptr<Liveness> liveness_ = std::make_shared<Liveness>();   // for helper threads that outlive us
    std::atomic<bool> backgrounded_{false}, backgroundRequested_{false}, gracefulStop_{false}, terminating_{false}, stopDelivered_{false}, closedLate_{false};
    std::mutex lifeMu_;
    std::condition_variable lifeCv_;
    struct PausedWork { std::function<void()> work; enum { Waiting, Running, Done, Dropped } state = Waiting; };
    std::mutex pausedWorkMu_;   // one caller of whilePaused() after the other
    std::shared_ptr<PausedWork> pausedWork_;   // guarded by lifeMu_, as is its state
    std::mutex slotMu_;
    std::unordered_map<const void*, uint32_t> slots_;
    std::map<std::pair<const void*, uint32_t>, uint32_t> threadSlots_;
    std::mutex threadsMu_;
    std::atomic<uint32_t> failedSpawnBase_{0}, failedSpawnSize_{0}, spawningBase_{0}, spawningSize_{0};
    uint32_t nextThreadId_ = 1;
    uint32_t stackTop_ = 0xBF000000u;

    // static data region
    uint32_t staticTop_ = 0, staticEnd_ = 0;
    std::unordered_map<std::string, uint32_t> interned_;
    std::mutex staticMu_;

    // environment
    uint32_t argc_ = 0, argv_ = 0, envp_ = 0, apple_ = 0;
    std::vector<std::pair<std::string, std::string>> env_;
    std::unordered_map<std::string, uint32_t> envAddrs_;
    mutable std::mutex envMu_;

    // exit
    struct AtExit { uint32_t fn, arg; bool hasArg; };
    std::vector<AtExit> atExit_;
    std::atomic<int64_t> lastTouchNs_{INT64_MIN / 2};
    std::mutex exitMu_;
    std::atomic<bool> exiting_{false};
    int exitCode_ = 0;
    std::atomic<bool> crashed_{false};   // the app asks for it while the game runs
    std::function<bool(Ctx&, const std::exception&)> hostErrorHook_;
    std::shared_ptr<Audio::Mixer> mixer_;
    mutable std::mutex glErrorMu_;
    std::vector<std::pair<std::string, std::string>> glErrorLines_;
    std::string crashReport_;
    std::string crashSignature_, crashKind_, crashLocation_, crashDetail_, executableHash_;
    std::array<uint32_t, 16> crashRegisters_{};
    mutable std::mutex logRingMu_;
    mutable std::deque<std::string> logRing_;
    std::mutex micMu_;
    std::deque<float> mic_;
    double micRate_ = 48000, micPos_ = 0;
    int micUsers_ = 0;
    // Recording diagnostics for the run log: the loudest sample since the last report, the frames
    // received and the frames the app asked for that had not arrived yet.
    float micPeak_ = 0;
    uint64_t micReceived_ = 0, micStarved_ = 0;
    void noteFrame(bool starts);
    // With speedMu_ held, from choosing a speed until it is in force: an earlier choice never comes after a later one.
    void applySpeed(double times);
    void countProcessorTime();
    SpeedGovernor governor_;
    std::unique_ptr<NumberFinder> numbers_;
    std::unique_ptr<NumberRules> rules_;
    std::unique_ptr<PictureCatcher> pictures_;
    std::unique_ptr<ScreenEffects> effects_;
    std::unique_ptr<Corruptor> corruptor_;
    std::unique_ptr<Glitcher> glitcher_;
    void keepNumbers();
    std::mutex speedMu_;
    bool speedUsed_ = false;                        // these three are guarded by speedMu_
    double processorSeen_ = 0, processorGame_ = 0;  // microseconds: at the last count, and what the game was told by then
    std::chrono::steady_clock::time_point micReported_{};
    mutable std::mutex fileRingMu_;
    mutable std::deque<FileRecord> fileRing_;
    uint64_t nextFileHandle_ = 0;
    void captureCrash(const CPU::Cpu& c, const std::string& kind, const std::string& detail);

    Session session_;
    std::function<void(TouchPhase, float, float, uint32_t)> touchHandler_;
    std::function<void(float, float, float)> accelHandler_;
    std::function<void(int32_t, bool)> keyHandler_;
    std::function<void(float, float, float, float, float, float)> joystickHandler_;

    // diagnostics
    mutable std::mutex memorySamplesMu_;
    std::deque<std::string> memorySamples_;   // last 10 minutes at the five-second cadence
    mutable std::mutex threadSamplesMu_;
    std::deque<std::string> threadSamples_; // bounded to the most recent 120 samples
    std::unordered_map<uint32_t, uint64_t> previousThreadCounts_;
    std::chrono::steady_clock::time_point threadSamplesStart_ = std::chrono::steady_clock::now();
    Perf perf_;
    mutable std::mutex missingMu_;
    std::set<std::string> missing_;
    MissingApiLog missingApis_;
    MissingApiLog defaultedApis_;
    std::unordered_set<std::string> defaulted_;
    std::set<std::string> calledImports_;   // symbols the app reaches through lazy (call) stubs
};

// Module registration (each lives in its own .cpp).
void registerLibcString(Process& p);
void registerCompilerRt(Process& p);
void registerLibcStdio(Process& p);
// Another set of standard streams (stdin, stdout, stderr) at `base`, `stride` bytes apart:
// Android's __sF array of 84-byte FILEs.
void registerStdioStreams(Process& p, uint32_t base, uint32_t stride);
void registerLibcStdlib(Process& p);
void registerLibcMath(Process& p);
void registerLibcTime(Process& p);
void registerLibcPthread(Process& p);
void pthreadsBroadcastStop(Process& p);
void registerLibcSystem(Process& p);
void registerCxxRuntime(Process& p);
void registerUnwinder(Process& p);
void registerLibStdcxx(Process& p);
void registerLibcxx(Process& p);
void registerLibcPosix(Process& p);
void registerLibcExtra(Process& p);   // after the other libc files: it aliases some of theirs
void registerZlib(Process& p);
void registerLibcNet(Process& p);
void registerCommonCrypto(Process& p);
void registerSqlite(Process& p);
std::string sqliteFiles(Process& p);   // the name of SQLite's way to files that keeps to the game's folders
void registerObjCRuntime(Process& p);
void registerFoundation(Process& p);
void registerUIKit(Process& p);

// Inner lines of the --report "perf" object. Legacy keys keep their formulas.
std::string perfJson(const Process::Perf& perf, double wallSeconds, uint64_t guestInstructions, uint64_t blocksDecoded);

} // namespace Hydrogen::Runtime
