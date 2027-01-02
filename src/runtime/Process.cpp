#include "Process.hpp"
#include "runtime/NumberFinder.hpp"
#include "NumberRules.hpp"
#include <charconv>
#include <unordered_set>
#include "Rest.hpp"
#include "MemoryDiagnostics.hpp"
#include "Support.hpp"
#include "compat/Profiles.hpp"
#include "libc/Unwind.hpp"
#include "runtime/objc/ObjC.hpp"
#include "runtime/gl/HostGL.hpp"
#include "runtime/gl/Glitch.hpp"
#include "runtime/gl/PictureCatcher.hpp"
#include "runtime/gl/ScreenEffect.hpp"
#include <cerrno>
#include <cstring>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include "audio/Audio.hpp"
#include "offline/ClashOffline.hpp"
#include "offline/VillageOffline.hpp"
#include "loader/ElfLoader.hpp"
#include "runtime/android/Android.hpp"
#include <cstdarg>
#include <cstdio>
#include <cxxabi.h>
#include <filesystem>
#include <pthread.h>
#include <sys/stat.h>
#include <strings.h>
#include <fcntl.h>
#include <climits>
#include <ctime>
#include <unistd.h>
#include <iomanip>
#if defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#elif defined(HVM_HAVE_OPENSSL)
#include <openssl/sha.h>
#endif
#ifndef HVM_COMMIT
#define HVM_COMMIT "unknown"
#endif

namespace fs = std::filesystem;

namespace Hydrogen::Runtime {

std::vector<uint8_t> hvmDigest(int alg, const std::string& s);
void flushGuestStdio(Process& p);   // libc/Stdio.cpp

namespace {
thread_local GuestThread* t_thread = nullptr;
thread_local uint64_t t_processIdentity = 0;
std::atomic<uint64_t> nextProcessIdentity{1};
// Live Process identities. Never destroyed: a host thread still running during
// static destruction (exit()) may ask whether a Process is live.
struct LiveIdentities {
    std::mutex mu;
    std::unordered_set<uint64_t> ids;
    std::unordered_set<uint64_t> withThreads;   // these have their GuestThreads too: a game that closes gives those up first
};
LiveIdentities& liveIdentities() {
    static auto* live = new LiveIdentities;
    return *live;
}

constexpr uint32_t kHeapBase = 0x10000000u, kHeapLimit = 0x80000000u;
constexpr uint32_t kStaticBase = 0x0E000000u, kStaticLimit = 0x10000000u;
constexpr uint32_t kMainStackSize = 1u << 20, kThreadStackSize = 512u << 10, kMinThreadStackSize = 16u << 10, kGuard = 64u << 10;

std::string demangle(const std::string& sym) {
    std::string s = sym;
    if (!s.empty() && s[0] == '_') s.erase(0, 1);
    if (s.compare(0, 2, "_Z") == 0) {
        int st = 0;
        char* d = abi::__cxa_demangle(s.c_str(), nullptr, nullptr, &st);
        if (d && st == 0) { std::string r = d; std::free(d); return r; }
        std::free(d);
    }
    return s;
}

// CoreFoundation-style function names: a verb (Create, Copy, Get, ...) followed by
// another word or the end ("CFHostCreateWithName", "SecTrustCopyPublicKey").
bool looksLikeFunction(const std::string& s) {
    if (s.size() < 3 || s[0] != '_' || s[1] == 'k' || !std::isupper(uint8_t(s[1]))) return false;
    for (const char* v : {"Create", "Copy", "Get", "Set", "Open", "Close", "Release", "Retain", "Read", "Write", "Dispose", "Invalidate"}) {
        const size_t n = std::strlen(v);
        for (size_t at = s.find(v, 2); at != std::string::npos; at = s.find(v, at + 1)) {
            const size_t after = at + n;
            if (std::islower(uint8_t(s[at - 1])) || std::isupper(uint8_t(s[at - 1])))
                if (after == s.size() || std::isupper(uint8_t(s[after]))) return true;
        }
    }
    return false;
}

bool looksLikeData(const std::string& s) {
    if (looksLikeFunction(s)) return false;
    auto starts = [&](const char* p) { return s.compare(0, std::strlen(p), p) == 0; };
    auto ends = [&](const char* p) { const size_t n = std::strlen(p); return s.size() >= n && s.compare(s.size() - n, n, p) == 0; };
    if (starts("__ZTV") || starts("__ZTI") || starts("__ZTS") || starts("__ZTT") ||
        starts("__ZSt4cout") || starts("__ZSt4cerr") || starts("__ZSt4clog") || starts("__ZSt3cin") ||
        starts("__NSConcrete") || starts("_OBJC_")) return true;
    if (ends("_S_empty_rep_storageE") || ends("_S_max_sizeE") || ends("_S_terminalE")) return true;
    if (s.size() > 2 && s[0] == '_' && s[1] == 'k' && std::isupper(uint8_t(s[2]))) return true;
    if (s.size() > 2 && s[0] == '_' && std::isupper(uint8_t(s[1])) &&
        (ends("Notification") || ends("Key") || ends("Mode") || ends("Domain") || ends("Name") || ends("Exception") ||
         ends("AttributeName") || ends("Identity") || ends("Callbacks") || ends("CallBacks") || ends("Preset") ||
         starts("_AVCaptureSessionPreset") || starts("_AVMediaType") || starts("_AVLayerVideoGravity") ||
         starts("_AVAudioSession") || starts("_AVAssetExportPreset") || starts("_AVFileType") ||
         starts("_AVVideo") || starts("_AVMetadata") || starts("_UIActivityType") || starts("_UITransitionContext") || starts("_UIFontTextStyle") ||
         starts("_ADBannerContentSizeIdentifier") || starts("_SLServiceType") ||
         starts("_ACAccountTypeIdentifier") || starts("_SKStoreProductParameter")))
        return true;
    return false;
}

// Host threads for guest threads get a generous stack: nested host↔guest
// calls (ObjC dispatch from host code, callbacks) recurse on it.
std::atomic<int> gInjectedSpawnFailures{0};   // test seam: Process::failNextHostThreadSpawns
std::atomic<int> gInjectedAttrInitFailures{0};   // test seam: Process::failNextHostThreadAttrInits

pthread_t spawnHostThread(std::function<void()> fn) {
    if (gInjectedSpawnFailures.load() > 0 && gInjectedSpawnFailures.fetch_sub(1) > 0)
        throw std::runtime_error("couldn't create host thread (injected failure)");
    auto* heapFn = new std::function<void()>(std::move(fn));
    pthread_t th;
    int r = 0;
    // On the phone the guest arena and the game's own memory leave little contiguous
    // address space: when an 8 MB stack cannot be mapped, a smaller one still runs
    // ordinary guest threads (Terraria's camera thread on the phone).
    for (const size_t stack : {size_t(8) << 20, size_t(2) << 20, size_t(1) << 20, size_t(512) << 10}) {
        pthread_attr_t attr;
        r = gInjectedAttrInitFailures.load() > 0 && gInjectedAttrInitFailures.fetch_sub(1) > 0 ? ENOMEM : pthread_attr_init(&attr);
        if (r != 0) break;   // attr is unusable: report the error, never destroy it
        pthread_attr_setstacksize(&attr, stack);
        r = pthread_create(&th, &attr, [](void* p) -> void* {
            std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()>*>(p));
            (*f)();
            return nullptr;
        }, heapFn);
        pthread_attr_destroy(&attr);
        if (r == 0) return th;
        if (r != EAGAIN && r != ENOMEM) break;
    }
    delete heapFn;
    throw std::runtime_error(std::string("couldn't create host thread (") + std::strerror(r) + ")");
}

} // namespace

uint8_t* hostSpan(Ctx& x, uint32_t p, uint64_t n) {
    if (n && uint64_t(p) + n > Memory::GuestArena::kArenaSize)
        throw CPU::GuestFault(CPU::Exit::MemFault, p, x.cpu.r[CPU::kPC], uint32_t(x.cpu.thumb), "invalid guest memory access (overflow)");
    return x.mem.host(p);
}

// ----------------------------------------------------------- lifecycle ---

Process::Process(ProcessConfig cfg) : cfg_(std::move(cfg)), identity_(nextProcessIdentity.fetch_add(1)), mixer_(std::make_shared<Audio::Mixer>()) {
    numbers_ = std::make_unique<NumberFinder>(*this);
    rules_ = std::make_unique<NumberRules>(*this);
    pictures_ = std::make_unique<PictureCatcher>(*this);
    effects_ = std::make_unique<ScreenEffects>(*this);
    corruptor_ = std::make_unique<Corruptor>(cfg_.corruption);
    glitcher_ = std::make_unique<Glitcher>(*this);
    mixer_->setCorruptor(corruptor_.get());
    if (const char* enabled = std::getenv("HVM_THREAD_LIVENESS"); enabled && std::strcmp(enabled, "1") == 0)
        cfg_.threadLiveness = true;
    if (const char* gl = std::getenv("HVM_GUEST_LIBS"); gl && std::strcmp(gl, "1") == 0)
        cfg_.guestLibs = true;
    if (cfg_.guestLibDir.empty()) {
        if (const char* gld = std::getenv("HVM_GUEST_LIB_DIR"); gld && *gld)
            cfg_.guestLibDir = gld;
    }
    // The app passes directory URLs' paths, which end in '/'. Path mapping joins
    // prefixes with the rest of a path, so keep both without a trailing slash
    // (a trailing slash here turned ".../Documents" into "<UUID>Documents").
    auto trimSlash = [](std::string s) { while (s.size() > 1 && s.back() == '/') s.pop_back(); return s; };
    cfg_.bundlePath = trimSlash(cfg_.bundlePath);
    cfg_.homePath = trimSlash(cfg_.homePath);
    cfg_.androidSystem = trimSlash(cfg_.androidSystem);
    homePath_ = trimSlash(cfg_.homePath.empty() ? fs::path(cfg_.bundlePath).parent_path().string() : cfg_.homePath);
    std::error_code ec;
    fs::create_directories(homePath_, ec);
    if (!cfg_.containerPath.empty()) findPlaces();
    for (const char* d : {"Documents", "Library", "Library/Caches", "Library/Preferences", "tmp"}) makeFolder(homePath_ + "/" + d);

    phoneLanguage_ = Loader::phoneLanguage(cfg_.language);
    // Before a recording, which notes the date. A replay brings the date it was recorded with.
    if (!cfg_.replayPath.empty()) cfg_.clockShiftSeconds = 0;
    // Back to today if anything from here on fails: without a game there is no destructor that does it.
    struct Today { bool needed = false; ~Today() { if (needed) setGuestWallShiftNs(0); } } today;
    if (cfg_.clockShiftSeconds) {
        setGuestWallShiftNs(cfg_.clockShiftSeconds * 1'000'000'000LL);
        today.needed = true;
    }
    if (!cfg_.replayPath.empty()) session_.startReplay(cfg_.replayPath);
    else if (!cfg_.recordPath.empty()) {
        std::string app = cfg_.bundlePath;
        if (const auto slash = app.find_last_of('/'); slash != std::string::npos) app = app.substr(slash + 1);
        // They are in the game's Library. Not a reason to not start the game when that is a link to somewhere else now.
        if (fenced(cfg_.recordPath) == cfg_.recordPath && fenced(cfg_.inputRecordingPath) == cfg_.inputRecordingPath)
            session_.startRecording(cfg_.recordPath, app, cfg_.detailedRecording, cfg_.inputRecordingPath);
        else logf(LogLevel::Warning, "This session isn't recorded: %s is a link out of the game's folder", cfg_.recordPath.c_str());
    }
    mem_ = std::make_unique<Memory::GuestArena>(cfg_.hostPageSize);
    if (cfg_.memoryBudgetBytes) mem_->setCommitBudget(cfg_.memoryBudgetBytes);
    engine_ = std::make_unique<CPU::Engine>(*mem_);
    heap_ = std::make_unique<Heap>(*mem_, kHeapBase, kHeapLimit);
    mem_->map(kStaticBase, 1u << 20, Memory::kProtRW);
    staticTop_ = kStaticBase;
    staticEnd_ = kStaticBase + (1u << 20);

    const auto digest = hvmDigest(1, homePath_);
    char uuidBuf[37];
    std::snprintf(uuidBuf, sizeof(uuidBuf),
                  "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                  digest[0], digest[1], digest[2], digest[3],
                  digest[4], digest[5], digest[6], digest[7],
                  digest[8], digest[9], digest[10], digest[11],
                  digest[12], digest[13], digest[14], digest[15]);
    guestHomePath_ = std::string("/var/mobile/Applications/") + uuidBuf;
    const std::string bundleName = fs::path(cfg_.bundlePath).filename().string();
    guestBundlePath_ = guestHomePath_ + "/" + (bundleName.empty() ? "App.app" : bundleName);

    // Phone mode: the iPhone's file system ignores case, so two bundle files whose names differ
    // only by case are one file there (the second copy wins at import). Say so up front.
    if (cfg_.phoneMode && !cfg_.bundlePath.empty()) {
        std::map<std::string, std::string> seen;
        size_t collisions = 0;
        for (auto it = fs::recursive_directory_iterator(cfg_.bundlePath, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::string rel = fs::relative(it->path(), cfg_.bundlePath, ec).string(), key = rel;
            for (char& c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
            auto [pos, fresh] = seen.emplace(key, rel);
            if (!fresh && pos->second != rel && ++collisions <= 20)
                logf(LogLevel::Warning, "phone mode: \"%s\" and \"%s\" are the same file on the iPhone (names differ only by case)", pos->second.c_str(), rel.c_str());
        }
        if (collisions > 20) logf(LogLevel::Warning, "phone mode: %zu case collisions in the bundle in all", collisions);
    }
    mainThreadOwner_ = std::make_unique<GuestThread>(*this);
    mainThread_ = mainThreadOwner_.get();
    mainThread_->id = nextThreadId_++;
    withThreads_.begin(identity_);
    static constexpr RestHooks kRestHooks{&Process::beginRest, &Process::endRest};
    setRestHooks(kRestHooks);
    t_thread = mainThread_;
    t_processIdentity = identity_;
    mainThread_->runsOn = std::this_thread::get_id();

    // An imported Android app (loader/Apk.hpp) says so in its generated Info.plist.
    if (cfg_.androidLib.empty() && !cfg_.bundlePath.empty()) {
        try {
            const fs::path plist = fs::path(cfg_.bundlePath) / "Info.plist";
            if (fs::exists(plist))
                if (auto info = Plist::parseFile(fenced(plist.string()))) {
                    if (const std::string lib = info->getString("HydrogenVMAndroidLibrary"); !lib.empty())
                        cfg_.androidLib = (fs::path(cfg_.bundlePath) / lib).string();
                    else if (info->getString("MinimumOSVersion") == "Android" &&
                             fs::is_regular_file(fs::path(cfg_.bundlePath) / "classes.dex"))
                        cfg_.androidLib = (fs::path(cfg_.bundlePath) / "classes.dex").string();
                }
        } catch (...) {}
    }
    registerLibcString(*this);
    registerLibcStdio(*this);
    registerLibcStdlib(*this);
    registerLibcMath(*this);
    registerCompilerRt(*this);
    registerLibcTime(*this);
    registerLibcPthread(*this);
    registerLibcSystem(*this);
    registerCxxRuntime(*this);
    registerObjCRuntime(*this);
    registerUnwinder(*this);
    registerLibStdcxx(*this);
    registerLibcxx(*this);
    registerLibcPosix(*this);
    registerLibcExtra(*this);
    registerZlib(*this);
    registerLibcNet(*this);
    registerCommonCrypto(*this);
    registerSqlite(*this);
    registerFoundation(*this);
    registerUIKit(*this);
    ArgReader::align64Args() = isAndroid();
    if (isAndroid()) Android::registerBionic(*this);
    Compat::initialize(*this);
    if (!cfg_.blockCachePath.empty() && engine_) {
        const size_t n = engine_->loadBlockCache(fenced(cfg_.blockCachePath));
        if (n) logf(LogLevel::Info, "BlockCache: loaded %zu cached blocks from %s", n, cfg_.blockCachePath.c_str());
    }
    today.needed = false;
}

Process::~Process() {
    {
        std::lock_guard<std::mutex> lk(liveness_->mu);
        liveness_->alive = false;
    }
    if (mixer_) mixer_->setCorruptor(nullptr);
    requestStop();
    // Wait (bounded) for guest threads to notice.
    bool alive = false;
    for (int i = 0; i < 200; ++i) {
        alive = false;
        {
            std::lock_guard<std::mutex> lk(threadsMu_);
            for (auto& [k, t] : threads_) alive |= !t->finished.load();
        }
        if (!alive) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    // Diagnose the slow stage, but never turn the deadline into permission to
    // free a live worker's HLE table, GuestThread or arena.
    if (alive) {
        const std::string stuck = describeRunningThreads();
        if (!stuck.empty()) std::fprintf(stderr, "[hvm:warn] Process teardown: guest threads still running 2 s after stop:\n%s", stuck.c_str());
    }
    joinHostThreads(true);
    try { HostGL::processEnd(*this); } catch (...) {}
    if (!cfg_.blockCachePath.empty() && !alive && engine_) {
        engine_->saveBlockCache(fenced(cfg_.blockCachePath));
    }
    unmapGuestDylibs();
    if (cfg_.clockShiftSeconds) setGuestWallShiftNs(0);
    if (speedUsed_) GuestClock::reset();
    withThreads_.end();
}
void Process::WithThreads::begin(uint64_t identity) {
    auto& live = liveIdentities();
    std::lock_guard<std::mutex> lk(live.mu);
    live.withThreads.insert(id = identity);
}
void Process::WithThreads::end() {
    if (!id) return;
    if (t_processIdentity == id) { t_thread = nullptr; t_processIdentity = 0; }
    auto& live = liveIdentities();
    std::lock_guard<std::mutex> lk(live.mu);
    live.withThreads.erase(id);
    id = 0;
}

void Process::joinHostThreads(bool includeRunning) {
    for (;;) {
        std::thread::native_handle_type host{};
        bool found = false;
        {
            std::lock_guard<std::mutex> lock(threadsMu_);
            for (auto& [id, thread] : threads_) {
                if (!thread->hostJoinable || (!includeRunning && !thread->finished.load())) continue;
                host = thread->host;
                thread->hostJoinable = false;
                found = true;
                break;
            }
        }
        if (!found) break;
        // finished is guest-visible completion. The host still notifies its CV
        // and clears TLS afterward, so even finished workers require a join.
        const int error = pthread_join(host, nullptr);
        if (error) {
            std::fprintf(stderr, "[hvm:error] cannot join owned guest host thread: %d\n", error);
            std::terminate(); // freeing potentially live runtime state is unsafe
        }
    }
}

void Process::requestStop() {
    engine_->requestStop();
    mixer_->stopAll();
    pthreadsBroadcastStop(*this);
    lifeCv_.notify_all();   // a backgrounded main thread is parked in waitWhileBackgrounded()
}

void Process::logStopSnapshot(const char* why) {
    std::lock_guard lock(stallMu_);   // run() waits with its end, and the watcher's, until this is written
    if (StallWatch* w = stallWatch_) { try { checkStall(*w, why); } catch (...) {} }
}
void Process::requestGracefulStop(double timeout) {
    if (stopping() || gracefulStop_.exchange(true)) return;
    // What every thread was doing when the player gave up: the log of a game that sat on a
    // loading screen then says what it was waiting for.
    logStopSnapshot("the player stopped the game");
    const auto handler = lifecycleHandler();
    if (!handler) {
        log(LogLevel::Info, "The app was still loading and never took the stop request; closing it, as iOS would");
        requestStop();
        return;
    }
    handler(Lifecycle::Terminate);
    // Watchdog: an app that doesn't get through its shutdown (or never runs its main loop) is stopped anyway.
    // Three outcomes at the deadline:
    //  - the main thread took the request and is still running guest code: it is saving, slower
    //    than on a real iPhone, so it gets up to three times the time before the watchdog fires;
    //  - the main thread never took the request but kept running guest code (a loading screen
    //    that loops until its assets are in, as Minecraft PE's does): iOS would close such an app
    //    too, and nothing was being saved, so it is stopped without a crash report;
    //  - otherwise (the save hung, or the main thread is stuck) it is a recorded failure.
    std::thread([this, timeout, live = liveness_] {
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        auto end = start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(timeout));
        const auto hardEnd = start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(timeout * 3));
        uint64_t lastMain = 0;
        { std::lock_guard<std::mutex> lk(live->mu); if (!live->alive || stopping()) return; lastMain = mainThreadInstructions(); }
        auto lastSample = start;
        bool mainProgressed = false;   // over the most recent full second
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            std::lock_guard<std::mutex> lk(live->mu);
            if (!live->alive || stopping()) return;
            const auto now = Clock::now();
            if (now - lastSample >= std::chrono::seconds(1)) {
                const uint64_t m = mainThreadInstructions();
                mainProgressed = m - lastMain >= 1000000;
                lastMain = m;
                lastSample = now;
            }
            if (now >= end && stopDelivered() && mainProgressed && end < hardEnd) {
                end = std::min(hardEnd, end + std::chrono::seconds(1));
                continue;
            }
            if (now >= end && !stopDelivered() && mainProgressed) {
                log(LogLevel::Info, "The app was busy (still loading) and never took the stop request; closing it, as iOS would");
                requestStop();
                return;
            }
            if (now >= end) {
                log(LogLevel::Warning, stopDelivered() ? "The app didn't finish saving in time; stopping it"
                                                       : "The app stopped responding and never took the stop request; stopping it");
                {
                    std::lock_guard<std::mutex> lk(exitMu_);
                    // It crashed before that, and is only slow to end: that is what the player gets to know.
                    if (crashed_) { requestStop(); return; }
                    crashed_ = true;
                    closedLate_ = true;
                    crashReport_ = stopDelivered() ? "The game did not finish saving before the watchdog stopped it."
                                                   : "The game stopped responding: it never took the request to close, and the watchdog stopped it.";
                    CPU::Cpu empty{}; // The guest is running: do not race its register writes.
                    captureCrash(empty, "graceful-stop-watchdog", "registers unavailable while running");
                }
                requestStop();
                return;
            }
        }
    }).detach();
}
bool Process::setSpeed(double times, bool fromRecording) {
    if (!(times > 0) || (session_.mode() == Session::Mode::Replay && !fromRecording)) return false;
    times = std::clamp(times, GuestClock::kSlowest, GuestClock::kFastest);
    std::lock_guard<std::mutex> lk(speedMu_);
    governor_.want(times, fromRecording);
    applySpeed(times);
    return true;
}
void Process::noteFrame(bool starts) {
    std::lock_guard<std::mutex> lk(speedMu_);
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    applySpeed(starts ? governor_.tick(now) : governor_.shown(now));
}
void Process::applySpeed(double times) {
    if (times == GuestClock::speed()) return;
    noteInput(SessionEvent::input(SessionEvent::Kind::Speed, 0, 0, float(times)));
    speedUsed_ = true;
    countProcessorTime();   // what was used until now went by the old speed
    GuestClock::setSpeed(times);
    mixer_->setSpeed(times);
    if (isAndroid()) Android::speedChanged(*this);
}
void Process::keepNumbers() { numbers_->keep(); }
void Process::countProcessorTime() {
    const double seen = double(std::clock()) * (1e6 / CLOCKS_PER_SEC);
    processorGame_ += (seen - processorSeen_) * GuestClock::speed();
    processorSeen_ = seen;
}
uint64_t Process::processorMicros() {
    std::lock_guard<std::mutex> lk(speedMu_);
    countProcessorTime();
    return uint64_t(processorGame_);
}
uint64_t Process::sessionMs() const {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - perf_.origin).count());
}
uint64_t Process::sessionSwaps() const {
    return perf_.gameSwaps.load(std::memory_order_relaxed);
}
uint64_t Process::sessionHooks() const {
    return perf_.frames.load(std::memory_order_relaxed);
}
void Process::recordFrameCheckpoint(uint64_t frameHash) {
    const auto mode = session_.mode();
    if (!session_.detailsActive()) return;
    const uint64_t frame = sessionHooks() + sessionSwaps();
    uint64_t callTotal = 0;
    uint64_t callHash = 14695981039346656037ull;
    if (const Diag::ThreadCallRing* ring = mainThread().cpu.call_ring.load(std::memory_order_acquire)) {
        const auto snap = ring->snapshot(32);
        callTotal = snap.total;
        for (const auto& rec : snap.calls) {
            const uint64_t packed = (uint64_t(rec.id) << 32) | uint32_t(rec.kind);
            callHash ^= packed;
            callHash *= 1099511628211ull;
        }
    }
    if (mode == Session::Mode::Record) {
        session_.recordCheckpoint(frame, frameHash, callTotal, callHash,
                                  sessionMs(), sessionSwaps(), sessionHooks());
    } else if (mode == Session::Mode::Replay) {
        if (!session_.checkCheckpoint(frame, frameHash, callTotal, callHash)) {
            log(LogLevel::Warning, session_.formatDivergence());
        }
    }
}
void Process::recordFrameCheckpoint(const uint8_t* rgba, int w, int h) {
    if (!session_.detailsActive() || !rgba || w <= 0 || h <= 0) return;
    const uint64_t frameHash = Session::fnv1a64(rgba, size_t(w) * size_t(h) * 4);
    recordFrameCheckpoint(frameHash);
}
void Process::noteInput(SessionEvent e) {
    if (session_.mode() != Session::Mode::Record) return;
    e.ms = sessionMs();
    e.swaps = sessionSwaps();
    e.hooks = sessionHooks();
    session_.note(e);
}

// Replay: feeds a recording's input back once the game has finished as many frames (GL swaps
// and main-loop ticks) as it had when the player gave it, or 1.5 s after the recorded time if it
// is drawing fewer (a slower machine, a static menu). Runs for the length of Process::run().
class SessionReplayer {
public:
    explicit SessionReplayer(Process& p) : p_(p) {
        if (p.session().mode() == Session::Mode::Replay && !p.session().events().empty())
            thread_ = std::thread([this] { loop(); });
    }
    ~SessionReplayer() {
        done_ = true;
        if (thread_.joinable()) thread_.join();
    }
private:
    void loop() {
        using namespace std::chrono;
        const auto& events = p_.session().events();
        size_t delivered = 0;
        const size_t leftOut = p_.session().leftOut();
        if (leftOut) p_.logf(LogLevel::Warning, "Replay: the recording has %zu step%s that a replay can't repeat", leftOut, leftOut == 1 ? "" : "s");
        for (const SessionEvent& e : events) {
            for (;;) {
                if (done_ || p_.stopping()) return;
                const uint64_t ms = uint64_t(duration_cast<milliseconds>(steady_clock::now() - p_.perf().origin).count());
                const uint64_t swaps = p_.perf().gameSwaps.load(std::memory_order_relaxed);
                const uint64_t hooks = p_.perf().frames.load(std::memory_order_relaxed);
                const bool ready = e.kind != SessionEvent::Kind::Touch || p_.acceptsTouches();   // the game's view is up
                const bool caughtUp = swaps >= e.swaps && hooks >= e.hooks;
                if (ready && (caughtUp || ms >= e.ms + 1500)) break;
                std::this_thread::sleep_for(milliseconds(2));
            }
            switch (e.kind) {
                case SessionEvent::Kind::Touch: p_.injectTouch(TouchPhase(e.phase), e.x, e.y, e.finger); break;
                case SessionEvent::Kind::Accel: p_.setAcceleration(e.x, e.y, e.z); break;
                case SessionEvent::Kind::Background: p_.enterBackground(); break;
                case SessionEvent::Kind::Foreground: p_.enterForeground(); break;
                case SessionEvent::Kind::Speed: p_.setSpeed(e.x, true); break;
                case SessionEvent::Kind::Number:
                    if (e.phase) p_.log(LogLevel::Warning, "Replay: the player put a number in the game back here. The replay goes on without that.");
                    else p_.logf(LogLevel::Warning, "Replay: the player changed a number in the game to %g here. The replay goes on without that.", double(e.x));
                    continue;
                default: break;
            }
            ++delivered;
        }
        const std::string inputs = std::to_string(delivered) + " recorded inputs delivered";
        if (leftOut) p_.log(LogLevel::Warning, "Replay: incomplete. " + inputs + ", " + std::to_string(leftOut) + " left out: the game may have taken another way");
        else p_.log(LogLevel::Info, "Replay: all " + inputs);
    }
    Process& p_;
    std::atomic<bool> done_{false};
    std::thread thread_;
};

std::function<void(Process::Lifecycle)> Process::lifecycleHandler() {
    std::lock_guard<std::mutex> lk(lifecycleHandlerMu_);
    return lifecycleHandler_;
}
void Process::setLifecycleHandler(std::function<void(Lifecycle)> h) {
    bool leftWhileLoading = false;
    {
        // The flag is read under the lock enterBackground() sets it under, so a request that races
        // the installation is delivered exactly once, by one side or the other.
        std::lock_guard<std::mutex> lk(lifecycleHandlerMu_);
        lifecycleHandler_ = h;
        leftWhileLoading = backgroundRequested_.load();
    }
    if (h && leftWhileLoading && !stopping()) h(Lifecycle::Background);
}
void Process::enterBackground() {
    if (stopping()) return;
    std::function<void(Lifecycle)> handler;
    {
        std::lock_guard<std::mutex> lk(lifecycleHandlerMu_);
        if (backgroundRequested_.exchange(true)) return;
        handler = lifecycleHandler_;
    }
    noteInput(SessionEvent::input(SessionEvent::Kind::Background));
    if (handler) handler(Lifecycle::Background);
}
void Process::enterForeground() {
    if (stopping()) return;
    std::function<void(Lifecycle)> handler;
    {
        std::lock_guard<std::mutex> lk(lifecycleHandlerMu_);
        handler = lifecycleHandler_;
        if (!handler && !backgroundRequested_.load()) return;   // still loading and never left
        backgroundRequested_ = false;
    }
    noteInput(SessionEvent::input(SessionEvent::Kind::Foreground));
    setBackgrounded(false);
    if (handler) handler(Lifecycle::Foreground);
}
Process::OtherThreadsPaused::OtherThreadsPaused(Process& p) : p_(p), self_(p.currentThread().cpu) { pauseOthers(); }
void Process::OtherThreadsPaused::pauseOthers() {
    const uint32_t self = p_.currentThread().id;
    for (uint32_t id : p_.liveThreadIds()) {
        if (id == self) continue;
        GuestThread* t = p_.findThreadById(id);
        if (!t || t->finished || std::find(paused_.begin(), paused_.end(), t) != paused_.end()) continue;
        p_.engine().suspend(t->cpu);
        paused_.push_back(t);
    }
}
bool Process::OtherThreadsPaused::atRest(double within) {
    using namespace std::chrono;
    if (!holdsStill_) p_.engine().holdStill(self_);
    holdsStill_ = true;
    const auto until = steady_clock::now() + duration_cast<steady_clock::duration>(duration<double>(within));
    for (;;) {
        pauseOthers();   // one of them may have been starting another
        const auto busy = std::find_if(paused_.begin(), paused_.end(), [](const GuestThread* t) { return !t->finished && !t->cpu.parked && !t->cpu.resting; });
        if (busy == paused_.end()) return true;
        if (p_.stopping()) return false;
        if (steady_clock::now() >= until) {
            if (within >= 0.5) {
                const uint32_t in = (*busy)->cpu.current_hle.load();
                p_.logf(LogLevel::Warning, "Paused: thread %u doesn't come to rest (in %s)", (*busy)->id, in < p_.engine().hleCount() ? p_.engine().hleName(in).c_str() : "the game's code");
            }
            return false;
        }
        std::this_thread::sleep_for(microseconds(200));
    }
}
Process::OtherThreadsPaused::~OtherThreadsPaused() {
    if (holdsStill_) p_.engine().letGo(self_);
    for (GuestThread* t : paused_) p_.engine().resume(t->cpu);
}
void Process::setBackgrounded(bool b) {
    {
        std::lock_guard<std::mutex> lk(lifeMu_);
        backgrounded_ = b;
    }
    mixer_->setAllPaused(b);
    lifeCv_.notify_all();
    if (memoryDiagEnabled()) {
        try { recordMemorySample(b ? "backgrounded" : "foregrounded"); } catch (...) {}
    }
}
void Process::waitWhileBackgrounded() {
    std::unique_lock<std::mutex> lk(lifeMu_);
    const auto over = [&] { return !backgrounded_.load() || !backgroundRequested_.load() || stopping() || gracefulStop_.load(); };
    for (;;) {
        lifeCv_.wait(lk, [&] { return over() || (pausedWork_ && pausedWork_->state == PausedWork::Waiting); });
        if (over()) return;
        const auto job = pausedWork_;
        job->state = PausedWork::Running;
        lk.unlock();
        bool done = false;
        try {
            OtherThreadsPaused others(*this);
            if (others.atRest(2)) { job->work(); done = true; }
        } catch (const std::exception& e) { logf(LogLevel::Warning, "Paused: %s", e.what()); }
        lk.lock();
        job->state = done ? PausedWork::Done : PausedWork::Dropped;
        lifeCv_.notify_all();
    }
}
bool Process::whilePaused(std::function<void()> work, double timeout) {
    std::lock_guard<std::mutex> one(pausedWorkMu_);
    std::unique_lock<std::mutex> lk(lifeMu_);
    const auto job = std::make_shared<PausedWork>();
    job->work = std::move(work);
    pausedWork_ = job;
    lifeCv_.notify_all();
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(timeout));
    // What has begun is waited for: it uses what belongs to the caller.
    while (job->state == PausedWork::Waiting) {
        const bool leaving = !backgroundRequested_.load() || stopping() || gracefulStop_.load();
        if (leaving || std::chrono::steady_clock::now() >= until) { job->state = PausedWork::Dropped; break; }
        lifeCv_.wait_for(lk, std::chrono::milliseconds(50));
    }
    lifeCv_.wait(lk, [&] { return job->state != PausedWork::Running; });
    pausedWork_ = nullptr;
    return job->state == PausedWork::Done;
}

void Process::load() {
    if (isAndroid()) { loadAndroid(); return; }
    const fs::path plist = fs::path(cfg_.bundlePath) / "Info.plist";
    if (fs::exists(plist)) infoPlist_ = Plist::parseFile(fenced(plist.string()));
    const auto offlineBackend = infoPlist_ ? infoPlist_->getString("HydrogenVMOfflineBackend") : "";
    if (!offlineBackend.empty()) {
        if (offlineBackend != "clash-2.1306.1")
            throw std::runtime_error("Unsupported HydrogenVMOfflineBackend: " + offlineBackend);
        cfg_.offlineClash = true;
        log(LogLevel::Info, "Guest package requests embedded offline backend clash-2.1306.1");
    }
    std::string exe = infoPlist_ ? infoPlist_->getString("CFBundleExecutable") : "";
    if (exe.empty()) exe = fs::path(cfg_.bundlePath).stem().string();
    executablePath_ = (fs::path(cfg_.bundlePath) / exe).string();
    guestExecutablePath_ = guestBundlePath_ + "/" + exe;

    const auto file = Loader::readFile(fenced(executablePath_));
    unsigned char digest[32];
#if defined(__APPLE__)
    CC_SHA256(file.data(), CC_LONG(file.size()), digest);
#elif defined(HVM_HAVE_OPENSSL)
    SHA256(file.data(), file.size(), digest);
#else
    const auto bytes = hvmDigest(2, std::string(file.begin(), file.end()));
    std::copy(bytes.begin(), bytes.end(), digest);
#endif
    std::ostringstream hash;
    for (auto b : digest) hash << std::hex << std::setw(2) << std::setfill('0') << unsigned(b);
    executableHash_ = hash.str();
    if(cfg_.offlineClash && executableHash_ != "3519d7954cb3dc16b9d7746cc5dbd2521d0209eea2bbc163f6ab7cdfa5e52397")
        throw std::runtime_error("Offline Clash requires the unchanged pinned 2.1306.1 executable");
    image_ = Loader::loadMachO(*mem_, file, executablePath_);
    logf(LogLevel::Info, "Loaded %s: %s, %zu imports, %zu initializers, entry %s",
         exe.c_str(), image_.cpuSubtype == Loader::kCpuArmV7S ? "armv7s" : image_.cpuSubtype == Loader::kCpuArmV6 ? "armv6" : "armv7",
         image_.binds.size(), image_.initializers.size(), describeAddress(image_.entry).c_str());
    if (cfg_.guestLibs) loadGuestDylibs();
    defineData("__mh_execute_header", image_.headerAddr);
    setupEnvironment();
    setupMainThread();
    bindImports();
    if(cfg_.offlineClash) {
        auto& offline=service<Offline::ClashOffline>();
        cfg_.loopbackNetwork=true;
        cfg_.loopbackAliases.push_back("game.clashroyaleapp.com");
        cfg_.loopbackPortOverrides[9339]=offline.port();
        onExit([&offline]{offline.stop();});
    } else if (Offline::VillageOffline::knows(*this)) {
        // Its server of 2012 is gone, so this is the only one it can have.
        auto& village = service<Offline::VillageOffline>();
        cfg_.loopbackNetwork = true;
        cfg_.loopbackAliases.push_back("game.clashofclans.com");
        cfg_.loopbackPortOverrides[9339] = village.port();
        onExit([&village] { village.stop(); });
    } else Offline::mendClashGuest(*this, executableHash_);

    // Old (pre-dyld-info) binaries call through __DATA,__dyld.
    if (const auto* s = image_.findSection("__DATA", "__dyld"); s && s->size >= 8) {
        mem_->write<uint32_t>(s->addr, *lookupSymbol("__hvm_dyld_lazy_entry"));
        mem_->write<uint32_t>(s->addr + 4, *lookupSymbol("__hvm_dyld_func_lookup"));
    }
    for (const auto& dylib : guestDylibs_) {
        if (const auto* s = dylib.findSection("__DATA", "__dyld"); s && s->size >= 8) {
            mem_->write<uint32_t>(s->addr, *lookupSymbol("__hvm_dyld_lazy_entry"));
            mem_->write<uint32_t>(s->addr + 4, *lookupSymbol("__hvm_dyld_func_lookup"));
        }
    }
    for (auto& h : loadedHooks_) h();
}

namespace {
bool isHostProvidedSystemDylib(const std::string& installName) {
    if (installName.rfind("/System/Library/", 0) == 0) return true;
    if (installName.rfind("/usr/lib/system/", 0) == 0) return true;
    if (installName.rfind("/usr/lib/", 0) != 0) return false;
    const std::string fname = fs::path(installName).filename().string();
    // Guest C++ runtime libraries and custom guest libraries must be loaded as guest dylibs when guestLibs is on.
    if (fname.rfind("libstdc++", 0) == 0 || fname.rfind("libc++", 0) == 0 ||
        fname.rfind("libgcc_s", 0) == 0 || fname.rfind("libguest", 0) == 0)
        return false;
    static const char* const kHostLibPrefixes[] = {
        "libSystem", "libc.", "libm.", "libpthread", "libdyld", "libdispatch",
        "libobjc", "libz.", "libz1", "libsqlite3", "libiconv", "libxml2",
        "libresolv", "libicucore", "libbsm", "libMobileGestalt", "libAccessibility",
        "libCRFSuite", "liblangid", "liblockdown", "libarchive", "libbz2",
        "liblzma", "libcupolicy", "libate", "libTelephonyUtilDynamic"
    };
    for (const char* prefix : kHostLibPrefixes)
        if (fname.rfind(prefix, 0) == 0) return true;
    return false;
}

std::vector<std::pair<std::string, bool>> peekDylibLoads(const std::vector<uint8_t>& bytes) {
    std::vector<std::pair<std::string, bool>> deps;
    const auto pr = Loader::probeMachO(bytes);
    if (!pr.isMachO || !pr.hasArm32 || !pr.error.empty()) return deps;
    const auto sl = Loader::selectSlice(bytes);
    if (sl.size < 28) return deps;
    const uint8_t* p = bytes.data() + sl.offset;
    uint32_t ncmds = 0, sizeofcmds = 0;
    std::memcpy(&ncmds, p + 16, 4);
    std::memcpy(&sizeofcmds, p + 20, 4);
    if (uint64_t(28) + sizeofcmds > sl.size) return deps;
    size_t off = 28;
    for (uint32_t i = 0; i < ncmds && off + 8 <= 28 + size_t(sizeofcmds); ++i) {
        uint32_t cmd = 0, sz = 0;
        std::memcpy(&cmd, p + off, 4);
        std::memcpy(&sz, p + off + 4, 4);
        if (sz < 8 || off + sz > 28 + size_t(sizeofcmds)) break;
        if ((cmd == 0xCu || cmd == 0x80000018u || cmd == 0x8000001Fu || cmd == 0x20u || cmd == 0x80000023u) && sz >= 12) {
            uint32_t strOff = 0;
            std::memcpy(&strOff, p + off + 8, 4);
            if (strOff < sz) {
                size_t len = 0;
                while (strOff + len < sz && p[off + strOff + len]) ++len;
                deps.emplace_back(std::string(reinterpret_cast<const char*>(p + off + strOff), len), cmd == 0x80000018u);
            }
        }
        off += sz;
    }
    return deps;
}
} // namespace

void Process::loadAndroid() {
    const std::string name = fs::path(cfg_.androidLib).filename().string();
    if (const fs::path plist = fs::path(cfg_.bundlePath) / "Info.plist"; fs::exists(plist)) infoPlist_ = Plist::parseFile(fenced(plist.string()));
    executablePath_ = cfg_.androidLib;
    guestExecutablePath_ = guestBundlePath_ + "/lib/" + name;
    setupEnvironment();
    if (auto env = lookupSymbol("android:environ")) mem_->write<uint32_t>(*env, envp_);
    setupMainThread();
    std::vector<std::string> missingFns = Android::loadLibraries(*this, cfg_.androidLib);
    {
        auto& L = service<Android::Library>();
        image_.headerAddr = Android::kLibraryBase;
        for (const auto& l : L.libs)
            for (const auto& [sym, addr] : l->so.image.symbols) image_.exports.emplace(sym, addr);
    }
    unimplementedImports_ = missingFns;
    if (!missingFns.empty()) {
        std::string list;
        for (size_t i = 0; i < missingFns.size(); ++i) list += (i ? ", " : "") + missingFns[i];
        logf(LogLevel::Info, "%zu imported functions aren't implemented yet (the game may still run until it calls one): %s",
             missingFns.size(), list.c_str());
    }
}

void Process::loadGuestDylibs() {
    uint32_t nextLoadAddr = std::max<uint32_t>(0x04000000u, (image_.highAddr + 0xFFFFu) & ~0xFFFFu);
    std::set<std::string> visited, inProgress;

    auto findDylibOnDisk = [&](const std::string& installName, const std::string& loaderDir) -> std::string {
        const std::string fname = fs::path(installName).filename().string();
        if (fname.empty()) return {};
        std::vector<fs::path> candidates;
        if (!cfg_.guestLibDir.empty()) candidates.push_back(fs::path(cfg_.guestLibDir) / fname);
        if (installName.rfind("@executable_path/", 0) == 0)
            candidates.push_back(fs::path(cfg_.bundlePath) / installName.substr(17));
        if (installName.rfind("@loader_path/", 0) == 0 && !loaderDir.empty())
            candidates.push_back(fs::path(loaderDir) / installName.substr(13));
        if (installName.rfind("@rpath/", 0) == 0) {
            candidates.push_back(fs::path(cfg_.bundlePath) / "Frameworks" / installName.substr(7));
            candidates.push_back(fs::path(cfg_.bundlePath) / installName.substr(7));
        }
        candidates.push_back(fs::path(cfg_.bundlePath) / "Frameworks" / fname);
        candidates.push_back(fs::path(cfg_.bundlePath) / fname);
        std::error_code ec;
        auto inside = [&](const fs::path& candidate, const std::string& root) {
            if (root.empty()) return false;
            ec.clear();
            const auto base = fs::weakly_canonical(root, ec);
            if (ec) return false;
            const auto target = fs::weakly_canonical(candidate, ec);
            if (ec) return false;
            return std::mismatch(base.begin(), base.end(), target.begin(), target.end()).first == base.end();
        };
        for (const auto& c : candidates) {
            if ((inside(c, cfg_.bundlePath) || inside(c, cfg_.guestLibDir)) && fs::is_regular_file(c, ec))
                return c.string();
        }
        return {};
    };

    std::function<void(const std::string&, bool, const std::string&)> visitDylib =
        [&](const std::string& installName, bool weak, const std::string& loaderDir) {
            const std::string key = fs::path(installName).filename().string();
            if (key.empty() || visited.count(key) || inProgress.count(key)) return;

            const std::string foundPath = findDylibOnDisk(installName, loaderDir);
            if (foundPath.empty()) {
                if (weak || isHostProvidedSystemDylib(installName)) return;
                throw Loader::MachOError("Missing guest dylib: " + installName +
                    (cfg_.guestLibDir.empty() ? " (no guestLibDir configured)" : " (searched in " + cfg_.guestLibDir + ")"));
            }

            inProgress.insert(key);
            const auto bytes = Loader::readFile(fenced(foundPath));
            for (const auto& [depName, depWeak] : peekDylibLoads(bytes))
                visitDylib(depName, depWeak, fs::path(foundPath).parent_path().string());

            Loader::Image dylibImg;
            try {
                // Measure the actual segment span, excluding unmapped __PAGEZERO.
                const auto slice = Loader::selectSlice(bytes);
                const auto* data = bytes.data() + slice.offset;
                auto word = [&](size_t off) { uint32_t v; std::memcpy(&v, data + off, 4); return v; };
                uint64_t lo = UINT64_MAX, hi = 0;
                if (slice.size >= 28 && uint64_t(28) + word(20) <= slice.size) {
                    const size_t end = 28 + size_t(word(20));
                    size_t off = 28;
                    for (uint32_t i = 0; i < word(16) && off + 8 <= end; ++i) {
                        const auto size = word(off + 4);
                        if (size < 8 || size > end - off) break;
                        if (word(off) == 1 && size >= 56 &&
                            std::memcmp(data + off + 8, "__PAGEZERO", 10) != 0 && word(off + 28)) {
                            lo = std::min(lo, uint64_t(word(off + 24)));
                            hi = std::max(hi, uint64_t(word(off + 24)) + word(off + 28));
                        }
                        off += size;
                    }
                }
                const uint64_t span = hi > lo ? hi - lo : 0;
                if (nextLoadAddr < kStaticBase && uint64_t(nextLoadAddr) + span > kStaticBase)
                    nextLoadAddr = kHeapLimit;
                dylibImg = Loader::loadMachO(*mem_, bytes, foundPath, Loader::LoadOptions{nextLoadAddr});
            } catch (const std::exception& e) {
                throw Loader::MachOError("Failed to load guest dylib " + installName + " (" + foundPath + "): " + e.what());
            }
            if (dylibImg.fileType != 6 /* MH_DYLIB */ && dylibImg.fileType != 8 /* MH_BUNDLE */)
                throw Loader::MachOError("Guest library " + installName + " (" + foundPath + ") is not an MH_DYLIB");
            nextLoadAddr = (dylibImg.highAddr + 0xFFFFu) & ~0xFFFFu;
            for (const auto& section : dylibImg.sections) {
                if (section.size && section.sectname.rfind("__objc_", 0) == 0) {
                    reportMissing("guest dylib Objective-C metadata: " + installName + " " + section.sectname);
                }
            }

            for (size_t i = 0; i < dylibImg.dylibs.size(); ++i)
                visitDylib(dylibImg.dylibs[i], i < dylibImg.dylibWeak.size() && dylibImg.dylibWeak[i],
                           fs::path(foundPath).parent_path().string());

            inProgress.erase(key);
            visited.insert(key);
            for (const auto& [sym, addr] : dylibImg.exports)
                guestExports_.emplace(sym, addr);
            logf(LogLevel::Info, "Loaded guest dylib %s at 0x%08x..0x%08x (slide 0x%08x, %zu exports, %zu imports, %zu initializers)",
                 key.c_str(), dylibImg.lowAddr, dylibImg.highAddr, dylibImg.slide,
                 dylibImg.exports.size(), dylibImg.binds.size(), dylibImg.initializers.size());
            guestDylibs_.push_back(std::move(dylibImg));
        };

    const std::string bundleDir = cfg_.bundlePath;
    for (size_t i = 0; i < image_.dylibs.size(); ++i)
        visitDylib(image_.dylibs[i], i < image_.dylibWeak.size() && image_.dylibWeak[i], bundleDir);
}

void Process::unmapGuestDylibs() {
    if (!mem_) return;
    for (const auto& dylib : guestDylibs_) {
        for (const auto& seg : dylib.segments) {
            if (!seg.vmsize || seg.name == "__PAGEZERO") continue;
            mem_->unmap(seg.vmaddr, seg.vmsize);
        }
    }
    guestDylibs_.clear();
    guestExports_.clear();
}

// -------------------------------------------------------------- symbols ---

namespace {
// The last host functions each guest thread called (the thread's own ring: guest
// threads are host threads). A crash report lists them, so "what did the app call
// just before it died, and what did it get back" needs no rerun with --trace.
struct HostCallCrumb {
    uint64_t process = 0;   // Process identity: a thread may outlive one Process and serve the next
    uint32_t hle = 0;       // the host function's HLE index (its name lives in the engine)
    uint32_t from = 0, result = 0;
    uint32_t serial = 0;    // which call this slot holds, so a nested call cannot overwrite the result
    bool returned = false;
};
struct HostCallRing {
    static constexpr unsigned kSize = 12;
    HostCallCrumb crumb[kSize];
    uint32_t next = 0;
};
thread_local HostCallRing tHostCalls;
// objc_msgSend and friends dispatch every method call: they would push everything else out.
bool crumbWorthy(const std::string& name) {
    return name.compare(0, 13, "_objc_msgSend") != 0 && name != "_objc_retain" && name != "_objc_release" &&
           name != "_objc_autorelease" && name != "_objc_retainAutoreleasedReturnValue" &&
           name != "_objc_storeStrong" && name != "_objc_autoreleaseReturnValue";
}
}

uint32_t Process::registerHostFunction(const std::string& debugName, HostFn fn) {
    const bool worthy = crumbWorthy(debugName);
    auto index = std::make_shared<uint32_t>(0);   // known once registered
    const uint32_t addr = engine_->registerHle(debugName, [this, fn = std::move(fn), debugName, worthy, index](CPU::Cpu& c) {
        if (cfg_.traceCalls) log(LogLevel::Debug, "→ " + debugName + " (from " + describeAddress(c.r[CPU::kLR]) + ")");
        HostCallCrumb* crumb = nullptr;
        uint32_t serial = 0;
        if (worthy) {
            HostCallRing& ring = tHostCalls;
            serial = ++ring.next;
            crumb = &ring.crumb[serial % HostCallRing::kSize];
            *crumb = {identity_, *index, c.r[CPU::kLR], 0, serial, false};
        }
        Ctx x{*this, c, *mem_};
        try {
            fn(x);
        } catch (const GuestThrow& g) {
            landGuestException(x, g.ue);   // e.g. -[NSException raise] inside an app's @try
            return;
        } catch (const ProcessExit&) {
            // This is intentional process control, not an HLE exception.
            // Let nested guest calls propagate Halt instead of manufacturing
            // HostError("stopping") in Engine::callHle.
            c.exit = CPU::Exit::Halt;
            return;
        } catch (const std::runtime_error& e) {
            if (!hostErrorHook_ || !hostErrorHook_(x, e)) throw;
            return;   // handled as an error, not a return value
        }
        // Only a normal return records a result: a call that threw, or whose guest
        // callback faulted, stays "did not return" and is never blamed for its r0.
        if (crumb && crumb->serial == serial) { crumb->result = c.r[0]; crumb->returned = true; }
    });
    *index = engine_->hleIndex(addr);
    return addr;
}

uint32_t Process::defineFunction(const std::string& name, HostFn fn) {
    const uint32_t addr = registerHostFunction(name, std::move(fn));
    std::lock_guard<std::mutex> lk(symMu_);
    symbols_[name] = addr;
    return addr;
}

void Process::defineData(const std::string& name, uint32_t addr) {
    std::lock_guard<std::mutex> lk(symMu_);
    symbols_[name] = addr;
}

uint32_t Process::defineDataBlock(const std::string& name, uint32_t size) {
    const uint32_t a = allocStatic(size);
    defineData(name, a);
    return a;
}

std::optional<uint32_t> Process::guestExports(const std::string& symbol) const {
    auto it = guestExports_.find(symbol);
    if (it != guestExports_.end()) return it->second;
    return std::nullopt;
}

std::optional<uint32_t> Process::lookupSymbol(const std::string& name) const {
    {
        std::lock_guard<std::mutex> lk(symMu_);
        auto it = symbols_.find(name);
        if (it != symbols_.end()) return it->second;
    }
    auto it = image_.exports.find(name);
    if (it != image_.exports.end()) return it->second;
    if (auto g = guestExports(name)) return *g;
    return std::nullopt;
}

std::vector<std::pair<std::string, uint32_t>> Process::symbolTable() const {
    std::lock_guard<std::mutex> lk(symMu_);
    return {symbols_.begin(), symbols_.end()};
}

void Process::addMissingSymbolResolver(MissingSymbolResolver fn) {
    missingResolvers_.push_back(std::move(fn));
}

uint32_t Process::resolveMissingSymbol(const std::string& name, MissingSymbolMode mode) {
    std::lock_guard<std::mutex> resolutionLock(resolutionMu_);
    {
        std::lock_guard<std::mutex> lk(symMu_);
        auto it = symbols_.find(name);
        if (it != symbols_.end()) return it->second;
    }
    for (auto& r : missingResolvers_)
        if (uint32_t a = r(name, mode)) { defineData(name, a); return a; }
    return 0;
}

uint32_t Process::makeMissingStub(const std::string& name) {
    // Data, by name, or because the app only takes its address (never calls it
    // through a lazy stub) and it has a Cocoa-style constant name (NSFooKey,
    // UIBackgroundTaskInvalid, NSGregorianCalendar, ...).
    const bool cocoaName = name.size() > 2 && name[0] == '_' && std::isupper(uint8_t(name[1]));
    // Missing C++ vtables and VTTs: instead of zeros (a virtual call then jumps to
    // address 0 with nothing to say why), fill the slots with stubs that name the
    // class and slot, so the crash report says what the app tried to call.
    const bool vtable = name.compare(0, 5, "__ZTV") == 0, vtt = name.compare(0, 5, "__ZTT") == 0;
    if (vtable || vtt) {
        const std::string pretty = demangle(name);
        auto trapTable = [&](uint32_t block, uint32_t firstSlotWord, uint32_t words) {
            for (uint32_t i = firstSlotWord; i < words; ++i) {
                const uint32_t slot = i - firstSlotWord;
                const std::string slotName = name + "$hvm_slot" + std::to_string(slot);
                supportRegistry(*this).record({SupportKind::Function, slotName, SupportStatus::Stub,
                                               "generated placeholder for a C++ virtual slot HydrogenVM does not provide"});
                const uint32_t fn = defineFunction(slotName, [this, pretty, slot](Ctx& x) {
                    const std::string what = "virtual function #" + std::to_string(slot) + " of " + pretty;
                    reportMissing(what);
                    if (!cfg_.stopOnMissingFunction) { x.cpu.r[0] = x.cpu.r[1] = 0; return; }   // keep going: like other missing functions
                    throw MissingFunction("Missing " + what + " (HydrogenVM doesn't provide this C++ class; called from " +
                                          describeAddress(x.cpu.r[CPU::kLR]) + ")");
                });
                mem_->write<uint32_t>(block + 4 * i, fn);
            }
        };
        if (vtable) {
            // [offset-to-top][typeinfo][slot 0...]: objects point at +8.
            const uint32_t a = defineDataBlock(name, 64);
            trapTable(a, 2, 16);
            log(LogLevel::Warning, "Missing data symbol " + pretty + " (virtual calls through it report the slot)");
            return a;
        }
        // VTT: every entry points at a stand-in vtable whose slots report the call;
        // the words before the address point (vbase/top offsets) stay 0.
        const uint32_t table = allocStatic(80);
        trapTable(table, 4, 20);
        const uint32_t a = defineDataBlock(name, 64);
        for (uint32_t i = 0; i < 16; ++i) mem_->write<uint32_t>(a + 4 * i, table + 16);
        log(LogLevel::Warning, "Missing data symbol " + pretty + " (virtual calls through it report the slot)");
        return a;
    }
    if (looksLikeData(name) || (cocoaName && !calledImports_.count(name) && !looksLikeFunction(name))) {
        const uint32_t a = defineDataBlock(name, 64);
        log(LogLevel::Warning, "Missing data symbol " + demangle(name) + " (using zeros)");
        return a;
    }
    const std::string pretty = demangle(name);
    // A placeholder must say so: crash bundles label its calls Stub, never Real.
    supportRegistry(*this).record({SupportKind::Function, name, SupportStatus::Stub,
                                   "generated placeholder for an import HydrogenVM does not provide"});
    return defineFunction(name, [this, pretty](Ctx& x) {
        reportMissing(pretty);
        if (cfg_.stopOnMissingFunction)
            throw MissingFunction("Missing function: " + pretty + " (called from " + describeAddress(x.cpu.r[CPU::kLR]) + ")");
        x.cpu.r[0] = x.cpu.r[1] = 0;
    });
}

uint32_t Process::resolveImport(const Loader::BindRecord& b) {
    if (auto a = lookupSymbol(b.symbol)) return *a;
    // A weak import that nothing provides is 0, as dyld does: apps weak-link
    // frameworks newer than their minimum OS and test for nil before use.
    // Calls through a lazy stub still get a stub that reports the missing
    // function (tests for availability use the address, not the stub).
    // Framework constants (strings, numbers) are still provided: they exist on every real device,
    // and apps that weak-link a framework use them without checking.
    if (b.weakImport && !b.lazy) {
        if (b.symbol.compare(0, 6, "_OBJC_") == 0) return 0;
        for (auto& r : missingResolvers_)
            if (uint32_t a = r(b.symbol, MissingSymbolMode::Import)) { defineData(b.symbol, a); return a; }
        return 0;
    }
    for (auto& r : missingResolvers_)
        if (uint32_t a = r(b.symbol, MissingSymbolMode::Import)) { defineData(b.symbol, a); return a; }
    return makeMissingStub(b.symbol);
}

void Process::bindImageImports(const Loader::Image& img,
                               std::vector<std::string>& missingFns,
                               std::unordered_map<std::string, uint32_t>& cache) {
    for (const auto& b : img.binds) if (b.lazy) calledImports_.insert(b.symbol);
    // Class and metaclass pointers inside the image's own class structures
    // (superclass, isa) always need a class, even when the import is weak:
    // dyld would refuse to load an app whose superclass is missing, and a nil
    // superclass would silently turn the subclass into a root class.
    const Loader::Section* objcData = img.findSection("__DATA", "__objc_data");
    auto inObjcData = [&](uint32_t a) { return objcData && a >= objcData->addr && a < objcData->addr + objcData->size; };
    for (const auto& b0 : img.binds) {
        Loader::BindRecord strong;
        const bool needsClass = b0.weakImport && inObjcData(b0.address) &&
            (b0.symbol.rfind("_OBJC_CLASS_$_", 0) == 0 || b0.symbol.rfind("_OBJC_METACLASS_$_", 0) == 0);
        if (needsClass) { strong = b0; strong.weakImport = false; }
        const Loader::BindRecord& b = needsClass ? strong : b0;
        const std::string key = needsClass ? b.symbol + "#class" : (b.weakImport && !b.lazy) ? b.symbol + "#weak" : b.symbol;
        uint32_t target;
        auto it = cache.find(key);
        if (it != cache.end()) target = it->second;
        else {
            const bool known = lookupSymbol(b.symbol).has_value();
            target = resolveImport(b);
            cache.emplace(key, target);
            if (!known && target && engine_->isHleAddress(target) &&
                engine_->hleName(engine_->hleIndex(target)) == b.symbol && !looksLikeData(b.symbol))
                missingFns.push_back(demangle(b.symbol));
        }
        switch (b.kind) {
            case Loader::BindKind::Pointer:
            case Loader::BindKind::TextAbsolute32:
                mem_->write<uint32_t>(b.address, target + uint32_t(b.addend));
                break;
            case Loader::BindKind::ExternalReloc:
                mem_->write<uint32_t>(b.address, mem_->read<uint32_t>(b.address) + target + uint32_t(b.addend));
                break;
            case Loader::BindKind::TextPcrel32:
                mem_->write<uint32_t>(b.address, target + uint32_t(b.addend) - (b.address + 4));
                break;
        }
    }
    // Weak binds (coalesced template instantiations, inline functions, operator
    // new/delete). The image may define these itself (a rebase already put its own
    // definition in the slot); we only override when HydrogenVM or another image
    // actually exports the symbol, and we never replace a real value with a
    // missing-function stub — the image's own weak definition stays.
    for (const auto& b : img.weakBinds) {
        const auto found = lookupSymbol(b.symbol);
        if (!found) continue;
        const uint32_t target = *found;
        switch (b.kind) {
            case Loader::BindKind::Pointer:
            case Loader::BindKind::TextAbsolute32:
                mem_->write<uint32_t>(b.address, target + uint32_t(b.addend));
                break;
            case Loader::BindKind::ExternalReloc:
                mem_->write<uint32_t>(b.address, mem_->read<uint32_t>(b.address) + target + uint32_t(b.addend));
                break;
            case Loader::BindKind::TextPcrel32:
                mem_->write<uint32_t>(b.address, target + uint32_t(b.addend) - (b.address + 4));
                break;
        }
    }
}

void Process::bindImports() {
    std::unordered_map<std::string, uint32_t> cache;
    std::vector<std::string> missingFns;
    for (const auto& dylib : guestDylibs_)
        bindImageImports(dylib, missingFns, cache);
    bindImageImports(image_, missingFns, cache);
    unimplementedImports_ = missingFns;
    if (!missingFns.empty()) {
        std::string list;
        for (size_t i = 0; i < missingFns.size(); ++i) list += (i ? ", " : "") + missingFns[i];
        logf(LogLevel::Info, "%zu imported functions aren't implemented yet (the app may still run until it calls one): %s",
             missingFns.size(), list.c_str());
    }
}

// ----------------------------------------------------------- environment ---

uint32_t Process::allocStatic(uint32_t size, uint32_t align) {
    std::lock_guard<std::mutex> lk(staticMu_);
    if (align < 4) align = 4;
    uint32_t a = (staticTop_ + align - 1) & ~(align - 1);
    if (a + size > staticEnd_) {
        const uint32_t newEnd = std::min<uint64_t>(kStaticLimit, (uint64_t(a) + size + (1u << 20) - 1) & ~uint64_t((1u << 20) - 1));
        if (a + size > newEnd) throw std::runtime_error("static guest data region exhausted");
        mem_->map(staticEnd_, newEnd - staticEnd_, Memory::kProtRW);
        staticEnd_ = newEnd;
    }
    staticTop_ = a + size;
    return a;
}

uint32_t Process::internCString(const std::string& s) {
    {
        std::lock_guard<std::mutex> lk(staticMu_);
        auto it = interned_.find(s);
        if (it != interned_.end()) return it->second;
    }
    const uint32_t a = allocStatic(uint32_t(s.size() + 1), 1);
    mem_->copyIn(a, s.c_str(), s.size() + 1);
    std::lock_guard<std::mutex> lk(staticMu_);
    return interned_.emplace(s, a).first->second;
}

uint32_t Process::allocCString(const std::string& s) {
    const uint32_t a = heap_->alloc(uint32_t(s.size() + 1));
    if (a) mem_->copyIn(a, s.c_str(), s.size() + 1);
    return a;
}

std::string Process::readCString(uint32_t addr, size_t max) const {
    if (!addr) return {};
    std::string out;
    while (out.size() < max) {
        const char ch = char(mem_->read<uint8_t>(addr + uint32_t(out.size())));
        if (!ch) break;
        out += ch;
    }
    return out;
}

void Process::setupEnvironment() {
    const std::string guestTmp = guestHomePath_ + "/tmp/";
    env_ = {
        {"HOME", guestHomePath_}, {"CFFIXED_USER_HOME", guestHomePath_}, {"TMPDIR", guestTmp},
        {"PATH", "/usr/bin:/bin:/usr/sbin:/sbin"}, {"USER", "mobile"}, {"LOGNAME", "mobile"},
        {"SHELL", "/bin/sh"}, {"__CF_USER_TEXT_ENCODING", "0x1F5:0:0"},
    };
    std::vector<std::string> args{guestExecutablePath_.empty() ? executablePath_ : guestExecutablePath_};
    for (auto& a : cfg_.extraArgs) args.push_back(a);
    argc_ = uint32_t(args.size());
    argv_ = allocStatic(uint32_t(args.size() + 1) * 4);
    for (size_t i = 0; i < args.size(); ++i) mem_->write<uint32_t>(argv_ + uint32_t(i) * 4, internCString(args[i]));
    mem_->write<uint32_t>(argv_ + uint32_t(args.size()) * 4, 0);
    if (isAndroid()) {   // as on every phone: Flutter finds the fonts with the first one
        env_.emplace_back("ANDROID_ROOT", "/system");
        env_.emplace_back("ANDROID_DATA", "/data");
    }
    envp_ = allocStatic(uint32_t(env_.size() + 1 + 32) * 4);   // room for setenv additions
    for (size_t i = 0; i < env_.size(); ++i) {
        const uint32_t s = internCString(env_[i].first + "=" + env_[i].second);
        envAddrs_[env_[i].first] = s + uint32_t(env_[i].first.size()) + 1;
        mem_->write<uint32_t>(envp_ + uint32_t(i) * 4, s);
    }
    mem_->write<uint32_t>(envp_ + uint32_t(env_.size()) * 4, 0);
    apple_ = allocStatic(8);
    mem_->write<uint32_t>(apple_, internCString(guestExecutablePath_.empty() ? executablePath_ : guestExecutablePath_));
    mem_->write<uint32_t>(apple_ + 4, 0);
}

namespace {
bool matchesPathPrefix(const std::string& path, const std::string& prefix) {
    if (prefix.empty() || path.compare(0, prefix.size(), prefix) != 0) return false;
    return path.size() == prefix.size() || path[prefix.size()] == '/';
}
// iOS reaches the same files as /var/... and /private/var/...; compare in the
// /var form so either spelling of a host or guest path matches.
std::string canonVar(const std::string& p) { return p.compare(0, 13, "/private/var/") == 0 ? p.substr(8) : p; }
} // namespace

std::string Process::phoneCaseFold(const std::string& host) const {
    if (!cfg_.phoneMode) return host;
    std::error_code ec;
    if (std::filesystem::exists(host, ec)) return host;
    // Start from the deepest root we own; resolve each following component case-insensitively.
    std::string root;
    if (matchesPathPrefix(host, bundlePath())) root = bundlePath();
    else if (matchesPathPrefix(host, homePath_)) root = homePath_;
    else return host;
    auto lower = [](std::string s) { for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; };
    std::filesystem::path cur = root;
    const std::filesystem::path rest = std::filesystem::path(host.substr(root.size())).relative_path();
    for (auto it = rest.begin(); it != rest.end(); ++it) {
        const std::filesystem::path next = cur / *it;
        if (std::filesystem::exists(next, ec)) { cur = next; continue; }
        const std::string want = lower(it->string());
        bool found = false;
        for (const auto& e : std::filesystem::directory_iterator(cur, ec)) {
            if (lower(e.path().filename().string()) == want) { cur = e.path(); found = true; break; }
        }
        if (!found) return host;   // not there in any case: the caller gets "no such file"
    }
    return cur.string();
}

// ".." in a link goes up from where its folder really is, so both ends are taken from the real folders.
static std::string realFolder(const fs::path& path) {
    std::error_code ec;
    const fs::path found = fs::weakly_canonical(path, ec);
    return ec ? path.string() : found.string();
}

void Process::findPlaces() {
    for (const auto& [folder, zone] : {std::pair{&homePath_, Zone::Home}, {&cfg_.bundlePath, Zone::Own}, {&cfg_.containerPath, Zone::App}}) {
        struct stat st;
        if (::lstat(folder->c_str(), &st) != 0) continue;
        // A link that a game has left in the place of one of its folders doesn't make the folder behind it the game's. Outside
        // of the app's folder no game can make one: that is how whoever started this one reaches the folders.
        if (S_ISLNK(st.st_mode) && matchesPathPrefix(realFolder(fs::path(*folder).parent_path()), realFolder(cfg_.containerPath)))
            logf(LogLevel::Warning, "%s is a link, so the game can't use it", folder->c_str());
        else if (::stat(folder->c_str(), &st) == 0) places_.push_back({uint64_t(st.st_dev), uint64_t(st.st_ino), zone});
    }
    // "Boot into Android" runs these apps as one program with the first, so they are its own too.
    auto apps = cfg_.androidApps;
    if (!cfg_.androidSystem.empty()) apps.push_back(cfg_.androidSystem);
    for (const auto& folder : apps)
        if (struct stat st; ::stat(folder.c_str(), &st) == 0) places_.push_back({uint64_t(st.st_dev), uint64_t(st.st_ino), Zone::Own});
}

// Follows every link on the way, also one whose target doesn't exist yet, and tells folders apart by what they are, not
// by name: /var is /private/var, and some file systems ignore case. Asked again at every use, as a game can make links
// and move them to where they lead elsewhere. (It is a check before the call, not a sandbox: iOS's own is around all.)
// `entry`: about the name at the end itself. A link there isn't followed, unless a '/' comes after it.
std::string Process::fenced(const std::string& host, bool entry) const {
    if (places_.empty() || host.empty() || host[0] != '/') return host;
    const std::string refused = "/dev/null" + host;   // a file, so nothing can be below it
    // The call that follows stops at a NUL and refuses what is longer than PATH_MAX. Neither is walked.
    if (host.size() >= PATH_MAX || host.find('\0') != std::string::npos) return refused;
    std::string here;                                             // the folder walked into so far; "" is "/"
    std::vector<std::pair<size_t, Zone>> at{{0, Zone::Outside}};  // the length of its path and its zone, for each one on the way
    std::vector<std::string> rest;                                // the names still to come, the next one last
    auto walk = [&rest](const std::string& path) {
        for (size_t end = path.size(); end > 0;) {
            const size_t slash = path.rfind('/', end - 1), from = slash == std::string::npos ? 0 : slash + 1;
            if (from < end) rest.push_back(path.substr(from, end - from));
            if (slash == std::string::npos) break;
            end = slash;
        }
    };
    auto fromTop = [&] { here.clear(); at = {{0, Zone::Outside}}; };
    struct stat st;
    // Nearly every path is in one of the game's folders: no need to come from the top.
    std::string below = host;
    for (const auto& [root, zone] : {std::pair{&cfg_.bundlePath, Zone::Own}, {&homePath_, Zone::Home}}) {
        const std::string path = canonVar(host), start = canonVar(*root);
        if (!matchesPathPrefix(path, start) || (::lstat(root->c_str(), &st) == 0 && S_ISLNK(st.st_mode))) continue;
        here = *root;
        at = {{here.size(), zone}};
        below = path.substr(start.size());
        break;
    }
    walk(below);
    for (int links = 0; !rest.empty();) {
        const std::string name = std::move(rest.back());
        rest.pop_back();
        if (name == ".") continue;
        if (name == "..") {
            // Nothing is made on the way either, as making a folder "with those above it" would do with one that isn't there.
            if (at.back().second == Zone::App && ::lstat(here.c_str(), &st) != 0) return refused;
            if (at.size() > 1) at.pop_back(), here.resize(at.back().first);
            else if (!here.empty()) { const std::string above = here.substr(0, here.rfind('/')); fromTop(); walk(above); }
            continue;
        }
        // The player's own backups of this game are in its home. They are for when the game has spoiled its save.
        const Zone in = at.back().second;
        Zone zone = in != Zone::Home ? in : ::strcasecmp(name.c_str(), "SaveBackups") == 0 ? Zone::App : Zone::Own;
        (here += '/') += name;
        if (::lstat(here.c_str(), &st) == 0) {
            if (S_ISLNK(st.st_mode)) {
                if (in == Zone::App) return refused;   // the link itself isn't this game's, wherever it leads
                if (entry && rest.empty() && !host.ends_with('/')) return zone == Zone::App ? refused : host;
                std::error_code ec;
                const std::string target = std::filesystem::read_symlink(here, ec).string();
                if (ec || ++links > 40) return refused;
                if (target.starts_with('/')) fromTop();
                else here.resize(at.back().first);
                walk(target);
                continue;
            }
            for (const Place& place : places_)
                if (place.device == uint64_t(st.st_dev) && place.file == uint64_t(st.st_ino)) { zone = place.zone; break; }
        } else if (errno == ENAMETOOLONG) return refused;   // it can't be looked at, so it isn't known where it leads
        at.emplace_back(here.size(), zone);
    }
    return at.back().second == Zone::App ? refused : host;
}

bool Process::isRoot(const std::string& host, Zone zone) const {
    if (places_.empty()) return false;
    std::string name = canonVar(host);
    while (name.size() > 1 && name.ends_with('/')) name.pop_back();
    if (name == canonVar(zone == Zone::Home ? homePath_ : cfg_.bundlePath)) return true;   // also when nothing is there now
    struct stat st;
    if (::lstat(host.c_str(), &st) != 0) return false;
    return std::ranges::any_of(places_, [&](const Place& p) { return p.zone == zone && p.device == uint64_t(st.st_dev) && p.file == uint64_t(st.st_ino); });
}
std::string Process::hostEntry(const std::string& guestPath, bool change) const {
    const std::string host = fenced(mapPath(guestPath), true);
    return change && (isRoot(host, Zone::Home) || isRoot(host, Zone::Own)) ? "/dev/null" + host : host;
}

bool Process::makeFolder(const std::string& host) const {
    std::error_code ec;
    const std::string folder = fenced(host);
    std::filesystem::create_directories(folder, ec);
    return std::filesystem::is_directory(folder, ec);
}

bool Process::writeFile(const std::string& host, std::string_view bytes) const {
    const std::string file = fenced(host), folder = file.substr(0, file.rfind('/') + 1);
    if (fenced(folder) != folder) return false;   // `host` is the home itself, which is in a folder of the app's
    // First under a name next to it that nothing has: not the game, not another thread, not a try that was cut off.
    std::string fresh;
    int fd = -1;
    for (unsigned n = 0; fd < 0; ++n) {
        fresh = folder + ".hvmtmp" + std::to_string(n);
        if (::strcasecmp(fresh.c_str(), file.c_str()) == 0) continue;   // `host` has such a name itself
        fd = ::open(fresh.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
        if (fd < 0 && errno != EEXIST && errno != EINTR) return false;
    }
    bool ok = true;
    for (size_t at = 0; ok && at < bytes.size();) {
        const ssize_t n = ::write(fd, bytes.data() + at, bytes.size() - at);
        if (n > 0) at += size_t(n);
        else ok = n < 0 && errno == EINTR;
    }
    ok = ::close(fd) == 0 && ok && ::rename(fresh.c_str(), file.c_str()) == 0;
    if (!ok) ::unlink(fresh.c_str());
    return ok;
}

std::string Process::hostPath(const std::string& guestPath) const { return fenced(mapPath(guestPath)); }

// Takes "folder/.." out of a full path. After a link it stays, and all that comes behind it: ".." is then the folder above
// where the link leads, which only the file system knows. `onlyFolders`: it also stays after what is no folder. Then the
// path leads nowhere, as it has to. A '/' at the end stays: what has one has to be a folder.
std::string Process::foldParents(const std::string& path, bool onlyFolders) const {
    if (path.size() >= PATH_MAX) return path;   // no file has such a name
    std::string out;
    for (size_t at = 0; at < path.size();) {
        const size_t end = std::min(path.find('/', at), path.size());
        const std::string name = path.substr(at, end - at);
        if (name == "..") {
            struct stat st;
            if (!out.empty()) {
                const bool there = ::lstat(mapPath(out).c_str(), &st) == 0;
                // For a game the folders above its own are there, whatever this device has.
                const bool above = matchesPathPrefix(guestHomePath_, canonVar(out)) || matchesPathPrefix(guestBundlePath_, canonVar(out));
                if ((there && S_ISLNK(st.st_mode)) || (onlyFolders && !above && !(there && S_ISDIR(st.st_mode)))) return out + "/" + path.substr(at);
                out.resize(out.rfind('/'));
            }
        } else if (!name.empty() && name != ".") {
            (out += '/') += name;
        }
        at = end + 1;
    }
    return out.empty() || path.ends_with('/') || path.ends_with("/.") ? out + "/" : out;
}

std::string Process::mapPath(const std::string& guestPath) const {
    if (guestPath.empty()) return {};
    std::string p = guestPath;
    if (p == "~") p = guestHomePath_;
    else if (p.compare(0, 2, "~/") == 0) p = guestHomePath_ + p.substr(1);
    // "<bundle>/../Documents" is the home's Documents, also when the home isn't next to the bundle (a game with mods).
    // And ".." leads into no other game's folder. For a relative path absoluteGuestPath does the same.
    if (p[0] == '/' && p.find("/..") != std::string::npos) p = foldParents(p, true);
    // Already a host path: leave it alone.
    if (matchesPathPrefix(canonVar(p), canonVar(bundlePath())) || matchesPathPrefix(canonVar(p), canonVar(homePath_))) return p;
    // A relative guest path is relative to the guest's working directory ("/" at launch).
    // Apps that never set one also open bundle files by bare name (PvZ: "resources.xml"), so
    // while the directory is still the launch one, a name that exists only in the bundle
    // resolves there. Fruit Ninja's "var/mobile/.../Fruit.app/..." still resolves from "/".
    if (p[0] != '/') {
        const std::string original = p;
        p = absoluteGuestPath(p);
        bool appSet;
        { std::lock_guard<std::mutex> lk(cwdMu_); appSet = cwdSetByApp_; }
        if (!appSet) {
            std::error_code ec;
            const std::string inBundle = bundlePath() + "/" + std::filesystem::path(original).lexically_normal().string();
            const std::string fromRoot = mapPath(p);
            if (!std::filesystem::exists(fromRoot, ec) && original.rfind("..", 0) != 0 && std::filesystem::exists(inBundle, ec))
                return inBundle;
            return fromRoot;
        }
    }
    const std::string norm = canonVar(p);
    // Android games read Linux's /proc; the phone has none (and a Linux host's own must not leak in).
    if (procPath && (norm == "/proc" || norm.rfind("/proc/", 0) == 0)) return procPath(norm);
    // Phone mode: the iPhone has no /proc or /sys; never let the Linux host's answer.
    if (cfg_.phoneMode && (matchesPathPrefix(norm, "/proc") || matchesPathPrefix(norm, "/sys")))
        return homePath_ + "/.hvm-phone-absent" + norm;
    if (systemPath && norm.starts_with("/system/"))
        if (std::string own = systemPath(norm); !own.empty()) return own;
    // "Boot into Android": Android's own files, such as the fonts of its apps.
    if (!cfg_.androidSystem.empty() && matchesPathPrefix(norm, "/system")) return cfg_.androidSystem + norm.substr(7);
    // The other installed apps are numbered: their own folders on the host could be anywhere.
    if (static const std::string installed = "/data/app/"; !cfg_.androidApps.empty() && norm.starts_with(installed)) {
        size_t number = 0;
        const char* const end = norm.data() + norm.size();
        const auto [after, bad] = std::from_chars(norm.data() + installed.size(), end, number);
        if (bad == std::errc() && number < cfg_.androidApps.size() && (after == end || *after == '/')) return cfg_.androidApps[number] + std::string(after, end);
    }
    // Guest paths, most specific first (the bundle sits inside the home).
    if (matchesPathPrefix(norm, guestBundlePath_)) {
        auto suffix = norm.substr(guestBundlePath_.size());
        // Unity probes extracted resources as children of the APK. Keep the
        // archive itself available for the ZIP reader and limit the alias to assets.
        if (isAndroid() && matchesPathPrefix(suffix, "/base.apk/assets"))
            suffix.erase(0, sizeof("/base.apk") - 1);
        return phoneCaseFold(bundlePath() + suffix);
    }
    if (matchesPathPrefix(norm, guestHomePath_)) return phoneCaseFold(homePath_ + norm.substr(guestHomePath_.size()));
    const std::string hostTmp = homePath_ + "/tmp";
    if (matchesPathPrefix(norm, "/tmp")) return hostTmp + norm.substr(4);
    if (matchesPathPrefix(norm, "/var/tmp")) return hostTmp + norm.substr(8);
    // A relative name made absolute against the launch directory before it got here (PvZ builds
    // a CFURL from "sounds/buttonclick.caf", which becomes "/sounds/buttonclick.caf"): the same
    // bundle rule as for relative names above. Without it the game found no sound or music and
    // stayed on a black screen after its logo.
    {
        bool appSet;
        { std::lock_guard<std::mutex> lk(cwdMu_); appSet = cwdSetByApp_; }
        if (!appSet && norm.size() > 1 && norm.find("/..") == std::string::npos) {
            std::error_code ec;
            const std::string inBundle = bundlePath() + norm;
            if (!std::filesystem::exists(p, ec) && std::filesystem::exists(inBundle, ec)) return inBundle;
        }
    }
    return p;
}

// What a link starts with that a game has made with a full path. It means nothing to the file system, and nor does one more
// '/', which a relative target of the game's own gets that starts like that.
static const std::string kWasFull = ".//";
std::string Process::linkTarget(const std::string& target, const std::string& link) const {
    if (target.empty() || target[0] != '/') return target.starts_with(kWasFull) ? "./" + target.substr(1) : target;
    std::string to = canonVar(hostPath(target));
    for (const std::string* root : {&cfg_.bundlePath, &homePath_})
        if (const std::string start = canonVar(*root); matchesPathPrefix(to, start)) { to = realFolder(*root) + to.substr(start.size()); break; }
    to = fs::path(to).lexically_relative(realFolder(fs::path(link).parent_path())).string();
    return to.empty() ? to : kWasFull + to;
}
std::string Process::linkDestination(const std::string& link, std::error_code& why) const {
    std::string to = fs::read_symlink(link, why).string();
    if (why) return {};
    if (to.starts_with('/')) return gameName(to);
    if (!to.starts_with(kWasFull)) return to;
    if (to.starts_with(kWasFull + "/")) return to.erase(2, 1);
    // From the link's folder up to one that both are in. A ".." further on can come after a link, and is the game's own.
    fs::path from = realFolder(fs::path(link).parent_path());
    for (to.erase(0, kWasFull.size()); to == ".." || to.starts_with("../"); to.erase(0, 3)) from = from.parent_path();
    return gameName(to.empty() || to == "." ? from.string() : (from / to).string());
}
int Process::lookAt(const std::string& guestPath, struct ::stat& out) const {
    const std::string host = hostEntry(guestPath);
    const int result = ::lstat(host.c_str(), &out);
    std::error_code why;
    if (result == 0 && S_ISLNK(out.st_mode)) out.st_size = off_t(linkDestination(host, why).size());
    return result;
}
std::string Process::gameName(const std::string& realPath) const {
    for (const std::string* root : {&cfg_.bundlePath, &homePath_})
        if (const std::string start = realFolder(*root); matchesPathPrefix(realPath, start)) return guestPath(*root + realPath.substr(start.size()));
    return guestPath(realPath);
}

int Process::changeFolder(const std::string& path) {
    const std::string host = hostPath(absoluteGuestPath(path));
    struct stat st;
    if (::stat(host.c_str(), &st) != 0) return errno;
    if (!S_ISDIR(st.st_mode)) return ENOTDIR;
    setGuestCwd(gameName(realFolder(host)));
    return 0;
}

std::string Process::absoluteGuestPath(const std::string& path) const {
    if (path.empty() || path[0] == '/') return path;
    return foldParents(guestCwd() + "/" + path, false);
}

std::string Process::guestPath(const std::string& hostPath) const {
    if (hostPath.empty()) return {};
    const std::string norm = canonVar(hostPath);
    if (matchesPathPrefix(norm, "/var/mobile/Applications")) return norm;
    // Longest host prefix first: the bundle, its home's tmp, then the home.
    const auto from = [&](const std::string& bundle, const std::string& home) -> std::string {
        const std::pair<std::string, std::string> mappings[] = {
            {canonVar(bundle), guestBundlePath_},
            {canonVar(home + "/tmp"), guestHomePath_ + "/tmp"},
            {canonVar(home), guestHomePath_},
        };
        const std::pair<std::string, std::string>* best = nullptr;
        for (const auto& m : mappings)
            if (!m.first.empty() && !m.second.empty() && matchesPathPrefix(norm, m.first) &&
                (!best || m.first.size() > best->first.size()))
                best = &m;
        return best ? best->second + norm.substr(best->first.size()) : std::string();
    };
    std::string guest = from(bundlePath(), homePath_);
    // An open file tells where it really is, which is somewhere else when a link leads to the game's folders.
    if (guest.empty() && norm.starts_with('/')) guest = from(realFolder(bundlePath()), realFolder(homePath_));
    return guest.empty() ? hostPath : guest;
}

std::string Process::getenv(const std::string& name) const {
    std::lock_guard<std::mutex> lk(envMu_);
    for (auto& [k, v] : env_) if (k == name) return v;
    return {};
}

uint32_t Process::getenvAddr(const std::string& name) const {
    std::lock_guard<std::mutex> lk(envMu_);
    auto it = envAddrs_.find(name);
    return it == envAddrs_.end() ? 0 : it->second;
}

void Process::setenv(const std::string& name, const std::string& value) {
    std::lock_guard<std::mutex> lk(envMu_);
    bool found = false;
    for (auto& [k, v] : env_) if (k == name) { v = value; found = true; }
    if (!found) env_.emplace_back(name, value);
    const uint32_t s = internCString(name + "=" + value);
    envAddrs_[name] = s + uint32_t(name.size()) + 1;
    if (env_.size() < 40) {
        for (size_t i = 0; i < env_.size(); ++i) {
            const auto& [k, v] = env_[i];
            mem_->write<uint32_t>(envp_ + uint32_t(i) * 4, envAddrs_[k] - uint32_t(k.size()) - 1);
        }
        mem_->write<uint32_t>(envp_ + uint32_t(env_.size()) * 4, 0);
    }
}

// --------------------------------------------------------------- threads ---

void Process::initThreadState(GuestThread& t, uint32_t stackSize, uint32_t stackAddr) {
    t.cpu.progress.enabled = cfg_.threadLiveness;
    if (!stackAddr) {
    {
        std::lock_guard<std::mutex> lk(threadsMu_);
        if (uint64_t(stackSize) + kGuard > uint64_t(stackTop_) - kHeapLimit)
            throw std::runtime_error("HydrogenVM: guest stack exceeds available stack space");
        stackTop_ -= stackSize + kGuard;
        t.stackBase = stackTop_ + kGuard;
    }
        } else { t.stackBase = stackAddr; }
    t.stackSize = stackSize;
    if (!stackAddr) mem_->map(t.stackBase, stackSize, Memory::kProtRW);
    // A guest-side block standing in for struct _pthread: the thread-specific data slots at
    // the start (TPIDRURO points here, slot 0 = self), errno after them. All 768 of Darwin's
    // slots are real memory, because apps read them without calling pthread_getspecific:
    // the compiler inlines it as "thread register + key * 4" (Unity's allocators do).
    t.self = allocStatic(kThreadSpecificSlots * 4 + 64, 64);
    t.errnoAddr = t.self + kThreadSpecificSlots * 4;
    mem_->write<uint32_t>(t.self, t.self);
    t.cpu.tpidruro = t.self;
    // The stack starts a page below the top of its mapping. On iOS the memory just above a
    // thread's first frame is readable (the argument and environment strings for the main
    // thread, the pthread structure for the others), and games read a little past a local
    // array there without harm: The Sandbox copies 324 bytes from a smaller buffer in its
    // drawing code, twelve bytes past the top, and crashed when placing an element.
    const uint32_t headroom = stackSize >= 64 * 1024 ? 4096 : 64;
    t.cpu.r[CPU::kSP] = t.stackBase + stackSize - headroom;
    t.cpu.fpscr = 0x03000000u;     // RunFast (flush-to-zero + default NaN), as iOS sets up
    t.cpu.user = &t;
    t.cpu.engine = engine_.get();
}

void Process::setupMainThread() {
    const uint32_t stack = image_.stackSize ? std::max(image_.stackSize, kMainStackSize) : kMainStackSize;
    initThreadState(*mainThread_, stack);
}

GuestThread* Process::currentThreadIfGuest() {
    return t_thread && t_processIdentity == identity_ ? t_thread : nullptr;
}

GuestThread& Process::currentThread() {
    // Another host thread can destroy the old Process. Compare a generation,
    // never dereference that old GuestThread just to decide which owner it had.
    if (t_thread && t_processIdentity == identity_) return *t_thread;
    // A host thread that isn't a guest thread (e.g. a UI callback) acts as main.
    return *mainThread_;
}

Process::LiveIdentity::LiveIdentity(uint64_t identity) : id(identity) {
    auto& live = liveIdentities();
    std::lock_guard<std::mutex> lk(live.mu);
    live.ids.insert(id);
}
Process::LiveIdentity::~LiveIdentity() {
    auto& live = liveIdentities();
    std::lock_guard<std::mutex> lk(live.mu);
    live.ids.erase(id);
}
bool Process::isLiveIdentity(uint64_t identity) {
    auto& live = liveIdentities();
    std::lock_guard<std::mutex> lk(live.mu);
    return live.ids.count(identity) != 0;
}

// The game of a thread that once began one may be closed by now, or run on another thread. A game that closes takes the same
// lock first. And one that runs on this very thread can't close meanwhile.
GuestThread* Process::beginRest() noexcept {
    GuestThread* t = t_thread;
    if (!t) return nullptr;
    {
        auto& live = liveIdentities();
        std::lock_guard<std::mutex> lk(live.mu);
        if (!live.withThreads.count(t_processIdentity) || t->runsOn.load() != std::this_thread::get_id()) return nullptr;
    }
    if (t->cpu.resting.load(std::memory_order_relaxed)) return nullptr;
    t->proc.engine().beginRest(t->cpu);
    return t;
}
void Process::endRest(GuestThread& t) noexcept { t.proc.engine().endRest(t.cpu); }

bool Process::isGuestBoundThread() const {
    return t_thread && t_processIdentity == identity_;
}

GuestThread* Process::findThread(uint32_t self) {
    if (mainThread_->self == self) return mainThread_;
    std::lock_guard<std::mutex> lk(threadsMu_);
    for (auto& [k, t] : threads_) if (t->self == self) return t.get();
    return nullptr;
}

uint32_t& Process::processSlot(const void* key) {
    std::lock_guard<std::mutex> lk(slotMu_);
    return slots_[key];   // node-based: the reference stays valid
}
uint32_t& Process::threadSlot(const void* key) {
    const uint32_t tid = currentThread().id;
    std::lock_guard<std::mutex> lk(slotMu_);
    return threadSlots_[{key, tid}];
}

std::string Process::describeRunningThreads() {
    std::string out;
    std::lock_guard<std::mutex> lk(threadsMu_);
    for (auto& [k, t] : threads_) {
        if (t->finished.load()) continue;
        const uint32_t hle = t->cpu.current_hle.load(std::memory_order_relaxed);
        out += "  thread " + std::to_string(t->id) + ": ";
        out += hle == 0xFFFFFFFFu ? std::string("running guest code") : "inside " + hleFunctionName(hle);
        if (const Diag::ThreadCallRing* ring = t->cpu.call_ring.load(std::memory_order_acquire)) {
            const auto tail = ring->last(8);
            if (!tail.empty()) {
                out += "; last calls:";
                for (const auto& r : tail) out += " " + (r.kind == Diag::CallKind::Hle ? hleFunctionName(r.id) : std::string("?"));
            }
        }
        out += "\n";
    }
    return out;
}

std::vector<uint32_t> Process::liveThreadIds() {
    std::vector<uint32_t> out{mainThread_->id};
    std::lock_guard<std::mutex> lk(threadsMu_);
    for (auto& [k, t] : threads_) if (!t->finished) out.push_back(t->id);
    return out;
}
GuestThread* Process::findThreadById(uint32_t id) {
    if (mainThread_->id == id) return mainThread_;
    std::lock_guard<std::mutex> lk(threadsMu_);
    for (auto& [k, t] : threads_) if (t->id == id) return t.get();
    return nullptr;
}

void Process::failNextHostThreadSpawns(int count) { gInjectedSpawnFailures = count; }
void Process::failNextHostThreadAttrInits(int count) { gInjectedAttrInitFailures = count; }

uint32_t Process::startThread(uint32_t fn, uint32_t arg, uint32_t stackSize, bool detached, uint32_t stackAddr) {
    if (stopping()) throw ProcessExit(exitCode_, "stopping");
    joinHostThreads(false); // reclaim the 8 MB native stacks of completed workers
    const uint64_t rounded = stackSize ? (uint64_t(stackSize) + 4095) & ~uint64_t(4095) : kThreadStackSize;
    if (rounded > UINT32_MAX) throw std::runtime_error("HydrogenVM: guest stack size is too large");
    if (stackAddr) {
        if ((stackAddr & 4095) || rounded != stackSize || stackSize < kMinThreadStackSize || uint64_t(stackAddr) + stackSize > UINT32_MAX)
            throw std::runtime_error("HydrogenVM: custom stack cannot hold normalized size");
        for (uint64_t page = stackAddr & ~uint64_t(4095); page < uint64_t(stackAddr) + stackSize; page += 4096)
            if ((mem_->protAt(uint32_t(page)) & Memory::kProtRW) != Memory::kProtRW)
                throw std::runtime_error("HydrogenVM: custom stack is not readable and writable");
    }
    auto t = std::make_unique<GuestThread>(*this);
    GuestThread* raw = t.get();
    initThreadState(*raw, std::max<uint32_t>(uint32_t(rounded), kMinThreadStackSize), stackAddr);
    // The guest stack is mapped by now: give it back if the thread never starts (callers hold threadsMu_).
    const uint32_t stackBase = raw->stackBase, mappedSize = raw->stackSize;
    const auto releaseStack = [&] {
        if (!stackAddr) mem_->unmap(stackBase, mappedSize);
        if (!stackAddr && stackTop_ == stackBase - kGuard) stackTop_ = stackBase + mappedSize;
        failedSpawnBase_ = stackBase;
        failedSpawnSize_ = mappedSize;
    };
    {
        std::lock_guard<std::mutex> lk(threadsMu_);
        raw->id = nextThreadId_++;
    }
    raw->detached = detached;
    engine_->beginRest(raw->cpu);   // until it begins: see threadMain()
    {
        std::lock_guard<std::mutex> lk(threadsMu_);
        if (stopping()) { releaseStack(); throw ProcessExit(exitCode_, "stopping"); }
        threads_[raw->self] = std::move(t);
        spawningBase_ = stackBase;
        spawningSize_ = mappedSize;
        try {
            raw->host = spawnHostThread([this, raw, fn, arg] { threadMain(raw, fn, arg); });
            raw->hostJoinable = true;
        } catch (...) {
            threads_.erase(raw->self);   // destroys the GuestThread (raw is dangling after this)
            releaseStack();
            throw;
        }
    }
    return raw->self;
}

// Between a crash and its report. So short that it needs no memory, as there may be none left.
static constexpr char kNoReportYet[] = "The app crashed";

// What is told about a crash needs memory, and that may be what the game ran out of. So each part is for itself: one that fails
// takes nothing else with it, nor the app.
template <class Part> static void attempt(Part&& part) {
    try { part(); } catch (...) {}
}

void Process::threadMain(GuestThread* t, uint32_t fn, uint32_t arg) {
    t_thread = t;
    t_processIdentity = identity_;
    t->runsOn = std::this_thread::get_id();
    engine_->endRest(t->cpu);   // nobody starts while the others stand still
    CPU::Engine::lastFault() = {};
    try {
        t->retval = uint32_t(engine_->callGuest(t->cpu, fn, {arg}));
    } catch (const CPU::GuestFault& f) {
        if (!t->pthreadExited && !exiting_ && !stopping()) finishCrash(t->cpu, f.exit);
    } catch (const std::exception& e) {
        if (!exiting_ && !stopping()) {
            std::lock_guard<std::mutex> lk(exitMu_);
            if (!crashed_) {
                crashed_ = true;
                attempt([&] { crashReport_ = std::string("HydrogenVM error: ") + e.what(); });
                attempt([&] { captureCrash(t->cpu, "hle-exception", e.what()); });
                attempt([&] { log(LogLevel::Error, crashReport_); });
                engine_->requestStop();
            }
        }
    }

    if (t->objcState) {
        // hostFunctionFor returns std::function<void(Cpu&)>. Its target is the
        // HLE adapter, not void(*)(Cpu&, uint32_t), so a target<> cast of
        // _objc_autoreleasePoolPop is null and never drains. Call the runtime.
        try {
            ObjC::rt(*this).drainPools(t->cpu);
        } catch (const std::exception& e) {
            log(LogLevel::Warning, std::string("autorelease pool drain on thread exit: ") + e.what());
        } catch (...) {
            log(LogLevel::Warning, "autorelease pool drain on thread exit failed");
        }
        if (t->objcStateFree) t->objcStateFree(t->objcState);
        t->objcState = nullptr;
    }
    try { HostGL::threadExit(*this); } catch (...) {}   // release a retired GL worker context this thread still holds
    {
        std::lock_guard<std::mutex> lk(t->m);
        t->finished = true;
    }
    t->cv.notify_all();
    t_thread = nullptr;
    t_processIdentity = 0;
}

bool Process::joinThread(uint32_t self, uint32_t* retval) {
    GuestThread* t = findThread(self);
    if (!t || t == mainThread_) return false;
    std::unique_lock<std::mutex> lk(t->m);
    while (!t->finished) {
        if (stopping()) throw ProcessExit(exitCode_, "stopping");
        restFor(t->cv, lk, std::chrono::milliseconds(50));
    }
    if (retval) *retval = t->retval;
    lk.unlock();
    joinHostThreads(false);
    return true;
}

void Process::detachThread(uint32_t self) {
    if (GuestThread* t = findThread(self)) t->detached = true;
}

// ------------------------------------------------------------------ exit ---

void Process::exit(int code, const std::string& why) {
    if (!exiting_.exchange(true)) {
        exitCode_ = code;
        logf(LogLevel::Info, "App exited with code %d%s%s", code, why.empty() ? "" : ": ", why.c_str());
    }
    requestStop();
    throw ProcessExit(code, why.empty() ? "exit" : why);
}

void Process::addAtExit(uint32_t fn, uint32_t arg, bool hasArg) {
    std::lock_guard<std::mutex> lk(exitMu_);
    atExit_.push_back({fn, arg, hasArg});
}

void Process::runAtExitHandlers(CPU::Cpu& cpu) {
    for (;;) {
        AtExit h;
        {
            std::lock_guard<std::mutex> lk(exitMu_);
            if (atExit_.empty()) return;
            h = atExit_.back();
            atExit_.pop_back();
        }
        if (h.hasArg) engine_->callGuest(cpu, h.fn, {h.arg});
        else engine_->callGuest(cpu, h.fn, {});
    }
}

// ------------------------------------------------------------------- run ---

// HVM_GUEST_PROFILE=<file>: sample every guest thread's current block about once
// a millisecond and write the hottest guest functions (and the host calls the
// guest is waiting in) to <file> when the app ends. Finds the guest code worth a
// native fast path.
namespace {
struct GuestSampler {
    Process& p;
    std::string path;
    std::atomic<bool> stop{false};
    std::thread th;
    std::mutex mu;
    std::unordered_map<uint32_t, uint64_t> guestBlocks, hostCallers, hostFns;
    uint64_t total = 0;
    GuestSampler(Process& proc, std::string out) : p(proc), path(std::move(out)) {
        th = std::thread([this] {
            while (!stop.load()) {
                std::this_thread::sleep_for(std::chrono::microseconds(1000));
                for (uint32_t id : p.liveThreadIds()) {
                    GuestThread* t = p.findThreadById(id);
                    if (!t) continue;
                    const bool inGuest = t->cpu.in_guest.load(std::memory_order_relaxed);
                    const uint32_t pc = inGuest ? t->cpu.block_pc : t->cpu.r[CPU::kLR];
                    if (!pc) continue;
                    const uint32_t hle = t->cpu.current_hle.load(std::memory_order_relaxed);
                    std::lock_guard<std::mutex> lk(mu);
                    ++(inGuest ? guestBlocks : hostCallers)[pc & ~1u];
                    if (!inGuest) ++hostFns[hle];
                    ++total;
                }
            }
        });
    }
    ~GuestSampler() {
        stop = true;
        if (th.joinable()) th.join();
        auto fold = [&](const std::unordered_map<uint32_t, uint64_t>& m) {
            std::map<std::string, uint64_t> bySym;
            for (auto& [pc, n] : m) {
                std::string d = p.describeAddress(pc);
                if (const size_t plus = d.rfind(" + "); plus != std::string::npos) d.resize(plus);
                bySym[d] += n;
            }
            std::vector<std::pair<uint64_t, std::string>> v;
            for (auto& [k, n] : bySym) v.emplace_back(n, k);
            std::sort(v.rbegin(), v.rend());
            return v;
        };
        const auto g = fold(guestBlocks), h = fold(hostCallers);
        uint64_t gsum = 0, hsum = 0;
        for (auto& e : g) gsum += e.first;
        for (auto& e : h) hsum += e.first;
        std::FILE* f = std::fopen(path.c_str(), "w");
        if (!f) return;
        std::fprintf(f, "samples %llu: guest code %.1f%%, host (HLE) calls %.1f%%\n\n", (unsigned long long)total,
                     total ? 100.0 * double(gsum) / double(total) : 0.0, total ? 100.0 * double(hsum) / double(total) : 0.0);
        std::fprintf(f, "## hottest guest functions (nearest symbol; stripped binaries map to the preceding export)\n");
        for (size_t i = 0; i < g.size() && i < 60; ++i)
            std::fprintf(f, "%6.2f%%  %s\n", 100.0 * double(g[i].first) / double(std::max<uint64_t>(total, 1)), g[i].second.c_str());
        std::vector<std::pair<uint64_t, uint32_t>> raw;
        for (auto& [pc, n] : guestBlocks) raw.emplace_back(n, pc);
        std::sort(raw.rbegin(), raw.rend());
        std::fprintf(f, "\n## hottest guest blocks\n");
        for (size_t i = 0; i < raw.size() && i < 40; ++i)
            std::fprintf(f, "%6.2f%%  0x%08x  %s\n", 100.0 * double(raw[i].first) / double(std::max<uint64_t>(total, 1)), raw[i].second,
                         p.describeAddress(raw[i].second).c_str());
        std::vector<std::pair<uint64_t, uint32_t>> fns;
        for (auto& [idx, n] : hostFns) fns.emplace_back(n, idx);
        std::sort(fns.rbegin(), fns.rend());
        std::fprintf(f, "\n## host functions the guest threads are in (blocking waits included)\n");
        for (size_t i = 0; i < fns.size() && i < 40; ++i)
            std::fprintf(f, "%6.2f%%  %s\n", 100.0 * double(fns[i].first) / double(std::max<uint64_t>(total, 1)),
                         fns[i].second == 0xFFFFFFFFu ? "(none: parked or between calls)" : p.hleFunctionName(fns[i].second).c_str());
        std::fprintf(f, "\n## guest code waiting in host calls (by caller)\n");
        for (size_t i = 0; i < h.size() && i < 40; ++i)
            std::fprintf(f, "%6.2f%%  %s\n", 100.0 * double(h[i].first) / double(std::max<uint64_t>(total, 1)), h[i].second.c_str());
        std::fclose(f);
    }
};

// One bounded sample every five seconds, independent of guest rendering and
// run-loop progress. Join before Process::run returns; never retain a Process.
// No GPU calls, guest execution, per-allocation logging or accumulating history.
struct MemorySampler {
    Process& p;
    std::mutex mu;
    std::condition_variable cv;
    bool stopped = false;
    std::thread thread;
    explicit MemorySampler(Process& proc) : p(proc) {
        p.recordMemorySample("run-start");
        thread = std::thread([this] {
            std::unique_lock<std::mutex> lock(mu);
            while (!cv.wait_for(lock, std::chrono::seconds(5), [this] { return stopped; })) {
                lock.unlock();
                try { p.recordMemorySample("interval"); } catch (...) { /* diagnostics must not stop a game */ }
                lock.lock();
            }
        });
    }
    ~MemorySampler() {
        { std::lock_guard<std::mutex> lock(mu); stopped = true; }
        cv.notify_one();
        if (thread.joinable()) thread.join();
        try { p.recordMemorySample("run-end"); } catch (...) {}
    }
};

struct ThreadLivenessSampler {
    Process& p;
    std::mutex mu;
    std::condition_variable cv;
    bool stopped = false;
    std::thread thread;
    explicit ThreadLivenessSampler(Process& process) : p(process) {
        p.recordThreadLiveness("run-start");
        thread = std::thread([this] {
            std::unique_lock<std::mutex> lock(mu);
            while (!cv.wait_for(lock, std::chrono::seconds(1), [this] { return stopped; })) {
                lock.unlock();
                try { p.recordThreadLiveness("interval"); }
                catch (const std::exception& e) {
                    try { p.log(LogLevel::Warning, std::string("Thread liveness sample unavailable: ") + e.what()); } catch (...) {}
                }
                lock.lock();
            }
        });
    }
    ~ThreadLivenessSampler() {
        { std::lock_guard<std::mutex> lock(mu); stopped = true; }
        cv.notify_one();
        if (thread.joinable()) thread.join();
        try { p.recordThreadLiveness("run-end"); } catch (...) {}
    }
};
} // namespace

struct StallWatcher {
    Process& p;
    Process::StallWatch* watch;
    std::mutex mu;
    std::condition_variable cv;
    bool stopped = false;
    std::thread thread;
    StallWatcher(Process& process, Process::StallWatch* w) : p(process), watch(w) {
        thread = std::thread([this] {
            std::unique_lock<std::mutex> lock(mu);
            // 20 ms ticks: a sample of where main is each tick, the stall check every second.
            for (unsigned tick = 1; !cv.wait_for(lock, std::chrono::milliseconds(20), [this] { return stopped; }); ++tick) {
                lock.unlock();
                try { p.sampleMain(*watch); } catch (...) {}
                if (tick % 50 == 0) { try { p.checkStall(*watch); } catch (...) {} }
                lock.lock();
            }
        });
    }
    ~StallWatcher() {
        { std::lock_guard<std::mutex> lock(mu); stopped = true; }
        cv.notify_one();
        if (thread.joinable()) thread.join();
    }
};

int Process::run() {
    std::unique_ptr<Process::StallWatch, void (*)(Process::StallWatch*)> stallState(newStallWatch(), &deleteStallWatch);
    StallWatcher stallWatcher(*this, stallState.get());
    { std::lock_guard lock(stallMu_); stallWatch_ = stallState.get(); }
    struct ClearWatch { Process& p; ~ClearWatch() { std::lock_guard lock(p.stallMu_); p.stallWatch_ = nullptr; } } clearWatch{*this};
    std::unique_ptr<ThreadLivenessSampler> threadSampler;
    if (cfg_.threadLiveness) {
        try { threadSampler = std::make_unique<ThreadLivenessSampler>(*this); }
        catch (...) { /* best-effort diagnostics, including allocation/thread creation */ }
    }
    std::unique_ptr<MemorySampler> memorySampler;
    if (memoryDiagEnabled()) {
        try { memorySampler = std::make_unique<MemorySampler>(*this); }
        catch (...) { /* best-effort diagnostics, including thread creation */ }
    }
    SessionReplayer replayer(*this);
    std::unique_ptr<GuestSampler> sampler;
    if (const char* prof = std::getenv("HVM_GUEST_PROFILE"); prof && *prof) sampler = std::make_unique<GuestSampler>(*this, prof);
    t_thread = mainThread_;
    t_processIdentity = identity_;
    mainThread_->runsOn = std::this_thread::get_id();
    CPU::Cpu& c = mainThread_->cpu;
    CPU::Engine::lastFault() = {};
    try {
        rules_->begin();   // the player's own rules for this game
        pictures_->reload();
        // dyld order: libSystem/libobjc setup (+load), dependent dylib initializers in dependency order, then the image's initializers.
        for (auto& h : preInitHooks_) h(c);
        if (isAndroid()) {
            Android::runInitializers(*this, c);
            exitCode_ = Android::runActivity(*this, c);
            throw ProcessExit(exitCode_, "activity finished");
        }
        const uint32_t pvars = allocStatic(20);
        for (const auto& dylib : guestDylibs_) {
            mem_->write<uint32_t>(pvars, dylib.headerAddr);
            for (const uint32_t fn : dylib.initializers)
                engine_->callGuest(c, fn, {argc_, argv_, envp_, apple_, pvars});
        }
        mem_->write<uint32_t>(pvars, image_.headerAddr);
        for (const uint32_t fn : image_.initializers)
            engine_->callGuest(c, fn, {argc_, argv_, envp_, apple_, pvars});

        if (image_.entryIsMain) {
            const int r = int(engine_->callGuest(c, image_.entry, {argc_, argv_, envp_, apple_}));
            // Returning from main() == exit(main()).
            const uint32_t exitFn = *lookupSymbol("_exit");
            engine_->callGuest(c, exitFn, {uint32_t(r)});
        } else {
            // crt1 `start` expects the kernel's stack: argc, argv[], 0, envp[], 0, apple[], 0.
            std::vector<uint32_t> words{argc_};
            for (uint32_t a = argv_;; a += 4) { const uint32_t v = mem_->read<uint32_t>(a); words.push_back(v); if (!v) break; }
            for (uint32_t a = envp_;; a += 4) { const uint32_t v = mem_->read<uint32_t>(a); words.push_back(v); if (!v) break; }
            for (uint32_t a = apple_;; a += 4) { const uint32_t v = mem_->read<uint32_t>(a); words.push_back(v); if (!v) break; }
            uint32_t sp = (c.r[CPU::kSP] - uint32_t(words.size()) * 4) & ~15u;
            for (size_t i = 0; i < words.size(); ++i) mem_->write<uint32_t>(sp + uint32_t(i) * 4, words[i]);
            c.r[CPU::kSP] = sp;
            c.r[CPU::kLR] = 0;
            c.r[CPU::kPC] = image_.entry & ~1u;
            c.thumb = image_.entry & 1;
            const CPU::Exit e = engine_->runToExit(c);
            if (!exiting_ && !(e == CPU::Exit::Halt && stopping())) {
                CPU::Engine::captureFault(c, e);
                finishCrash(c, e);
            }
        }
    } catch (const CPU::GuestFault& f) {
        if (!exiting_ && !(f.exit == CPU::Exit::Halt && stopping())) finishCrash(c, f.exit);
    } catch (const ProcessExit&) {
        // exit() called directly from host code
    } catch (const std::exception& e) {
        if (!exiting_) {
            // Another thread's report may have come first, or the watchdog's: the player closed the game, which is no crash
            // to them. That one stays as it is, with all that belongs to it, and this error is only in the log.
            bool first = false;
            {
                std::lock_guard<std::mutex> lk(exitMu_);   // the watchdog of closing the game may be about to write its own report
                crashed_ = true;   // before the game's last words are written down: see finishCrash()
                first = crashReport_.empty();
                if (first) crashReport_ = kNoReportYet;
            }
            try { flushGuestStdio(*this); } catch (...) {}
            std::lock_guard<std::mutex> lk(exitMu_);
            // The game's settings are still to be written after this, and its memory given back.
            const auto report = [&] { return std::string("HydrogenVM error: ") + e.what(); };
            if (first) {
                attempt([&] { crashReport_ = report(); });
                attempt([&] { captureCrash(c, "hle-exception", e.what()); });
            }
            attempt([&] { log(LogLevel::Error, report() + " (" + memoryNote() + ")"); });
        }
    }
    // However it ended: a save that the game wrote and didn't close yet is a save all the same.
    try { flushGuestStdio(*this); } catch (...) {}
    for (auto& h : exitHooks_) {
        try { h(); } catch (const std::exception& e) { logf(LogLevel::Warning, "exit hook failed: %s", e.what()); }
    }
    requestStop();
    sampler.reset();
    return crashed_ ? -1 : exitCode_;
}

uint32_t Process::insn32At(uint32_t pc, bool thumb) const {
    try {
        if (!mem_->isMapped(pc) || !mem_->isMapped(pc + 3)) return 0;
        return thumb ? (uint32_t(mem_->read<uint16_t>(pc)) << 16 | mem_->read<uint16_t>(pc + 2)) : mem_->read<uint32_t>(pc);
    } catch (...) {
        return 0;
    }
}

// The host functions this thread is inside right now, innermost first ("-[NSString copy] <-
// +[NSString stringWithFormat:]"): for a zombie's "allocated by", the API that made the object.
std::string Process::activeHostCalls() const {
    const HostCallRing& ring = tHostCalls;
    std::string out;
    for (uint32_t i = 0; i < HostCallRing::kSize; ++i) {
        const HostCallCrumb& cr = ring.crumb[(ring.next - i + HostCallRing::kSize) % HostCallRing::kSize];
        if (!cr.serial || cr.process != identity_ || cr.returned) continue;
        out += (out.empty() ? "" : " <- ") + engine_->hleName(cr.hle);
    }
    return out;
}

// "Last host calls" and "likely cause" lines for a crash report. Read on the crashing
// thread, so the host-call ring is that thread's.
std::string Process::crashClues(CPU::Exit why, uint32_t insn, bool thumb) const {
    std::string out;
    std::vector<const HostCallCrumb*> calls;   // oldest first
    const HostCallRing& ring = tHostCalls;
    for (uint32_t i = 1; i <= HostCallRing::kSize; ++i) {
        const HostCallCrumb& cr = ring.crumb[(ring.next + i) % HostCallRing::kSize];
        if (cr.serial && cr.process == identity_) calls.push_back(&cr);
    }
    auto name = [&](const HostCallCrumb* cr) { return engine_->hleName(cr->hle); };
    char buf[96];
    if (!calls.empty()) {
        out += "  last host calls (oldest first):\n";
        for (const HostCallCrumb* cr : calls) {
            if (cr->returned) std::snprintf(buf, sizeof buf, " -> 0x%08x", cr->result);
            else std::snprintf(buf, sizeof buf, " (did not return)");
            out += "    " + name(cr) + buf + " from " + describeAddress(cr->from) + "\n";
        }
    }
    std::vector<std::string> clues;
    // Thumb udf #254 (0xdefe) / ARM 0xe7ffdefe: what __builtin_trap and many asserts compile to.
    const bool trap = why == CPU::Exit::Breakpoint || (thumb ? (insn >> 16) == 0xdefe : insn == 0xe7ffdefe);
    if (trap) {
        clues.push_back("the app stopped itself on purpose (__builtin_trap or an assertion): look at what it checked just before");
        const auto gl = glErrorLog();
        if (!gl.empty()) clues.push_back("the app saw GL errors before it stopped; first: " + gl.front());
    }
    if (why == CPU::Exit::MemFault && !calls.empty()) {
        // A NULL access right after a host function returned 0: that function's result is the usual suspect.
        for (auto it = calls.rbegin(); it != calls.rend() && it - calls.rbegin() < 3; ++it)
            if ((*it)->returned && (*it)->result == 0) {
                clues.push_back(name(*it) + " returned 0 just before: if the app expected an object or buffer, that function is the likely cause");
                break;
            }
    }
    if (!calls.empty() && !calls.back()->returned)
        clues.push_back("the crash happened inside " + name(calls.back()) + " (or code it called back into)");
    for (const auto& c : clues) out += "  likely cause: " + c + "\n";
    // Files the app asked for and did not get, and the last ones it did: a missing or short
    // asset is a common reason for an app to give up (Survivalcraft: "Could not load Manifest asset").
    {
        const std::vector<FileRecord> files = fileRing();
        std::vector<const FileRecord*> missed, opened;
        for (auto it = files.rbegin(); it != files.rend(); ++it) {
            if (it->hostResult != 0) { if (missed.size() < 6) missed.push_back(&*it); }
            else if (opened.size() < 4) opened.push_back(&*it);
        }
        if (!missed.empty()) {
            out += "  files the app could not open (latest last):\n";
            for (auto it = missed.rbegin(); it != missed.rend(); ++it)
                out += "    " + (*it)->api + " " + (*it)->path + ": " + std::strerror((*it)->hostResult) + "\n";
        }
        if (!opened.empty()) {
            out += "  last files opened (latest last):\n";
            for (auto it = opened.rbegin(); it != opened.rend(); ++it) {
                char sizes[96];
                // "at least": single-character reads are published in 4 KB steps, positioned reads not at all
                std::snprintf(sizes, sizeof sizes, " (%lld bytes, at least %lld read)", (long long)(*it)->size, (long long)(*it)->bytesRead);
                out += "    " + (*it)->api + " " + (*it)->path + sizes + "\n";
            }
        }
    }
    return out;
}

void Process::finishCrash(const CPU::Cpu& c, CPU::Exit e) {
    bool closes = false;
    {
        std::lock_guard<std::mutex> lk(exitMu_);
        if (crashed_ || exiting_) return;
        closes = terminating_.load();
        // Known from here on, as the next line can take long and the player may close the game meanwhile. The report belongs
        // to this one from now on, and nobody else writes one.
        if (!closes) { crashed_ = true; crashReport_ = kNoReportYet; }
    }
    try { flushGuestStdio(*this); } catch (...) {}   // what the app printed before dying is the most useful clue
    if (closes) {
        log(LogLevel::Info, "The app saved and closed");
        requestStop();
        return;
    }
    std::lock_guard<std::mutex> lk(exitMu_);
    const CPU::FaultSnapshot& f = CPU::Engine::lastFault();
    CPU::Cpu at;
    std::memcpy(at.r, f.valid ? f.r : c.r, sizeof at.r);
    at.thumb = f.valid ? f.thumb : c.thumb;
    at.exit_info = f.valid ? f.info : c.exit_info;
    const CPU::Exit why = f.valid ? f.exit : e;
    // First what is known in any case.
    if (why == CPU::Exit::HostError) {
        attempt([&] {
            crashReport_ = "Stopped: " + CPU::Engine::lastHostError();
            log(LogLevel::Error, crashReport_ + " (" + memoryNote() + ")");
        });
    }
    attempt([&] { crashReport_ = describeCrash(at, why); });
    attempt([&] { captureCrash(at, std::to_string(int(why)), why == CPU::Exit::HostError ? CPU::Engine::lastHostError() : ""); });
    attempt([&] { log(LogLevel::Error, crashReport_); });
    engine_->requestStop();
}

std::string Process::describeCrash(const CPU::Cpu& c, CPU::Exit why) {
    const uint32_t* const r = c.r;
    const uint32_t info = c.exit_info;
    std::string head;
    char buf[256];
    switch (why) {
        case CPU::Exit::MemFault:
            std::snprintf(buf, sizeof buf, "Crash: bad memory access at 0x%08x", info);
            head = buf;
            if (engine_->isHleAddress(info & ~3u))
                head += " (inside missing data symbol " + engine_->hleName(engine_->hleIndex(info & ~3u)) + ")";
            else if (info < 0x1000) head += " (NULL pointer)";
            break;
        case CPU::Exit::Undefined: {
            const uint32_t insn = c.thumb ? (uint32_t(mem_->read<uint16_t>(r[15])) << 16 | mem_->read<uint16_t>(r[15] + 2)) : mem_->read<uint32_t>(r[15]);
            if (c.thumb ? (insn >> 16) == 0xdefe : insn == 0xe7ffdefe)   // __builtin_trap: not an emulator gap
                std::snprintf(buf, sizeof buf, "Crash: the app stopped itself (trap 0x%08x) at %s", insn, describeAddress(r[15]).c_str());
            else
                std::snprintf(buf, sizeof buf, "Crash: unsupported instruction 0x%08x at %s", insn, describeAddress(r[15]).c_str());
            head = buf;
            break;
        }
        case CPU::Exit::Breakpoint: head = "Crash: breakpoint / trap instruction (often __builtin_trap or an assertion)"; break;
        case CPU::Exit::Svc: std::snprintf(buf, sizeof buf, "Crash: direct system call (svc #%u) isn't supported", info); head = buf; break;
        case CPU::Exit::HostError: head = "Stopped: " + CPU::Engine::lastHostError(); break;
        case CPU::Exit::Halt: head = "Stopped"; break;
        default: head = "Crash"; break;
    }
    std::string rep = head + "\n";
    std::snprintf(buf, sizeof buf, "  pc %s\n  lr %s\n", describeAddress(r[15]).c_str(), describeAddress(r[14]).c_str());
    rep += buf;
    for (int i = 0; i < 16; i += 4) {
        std::snprintf(buf, sizeof buf, "  r%-2d %08x  r%-2d %08x  r%-2d %08x  r%-2d %08x\n", i, r[i], i + 1, r[i + 1], i + 2, r[i + 2], i + 3, r[i + 3]);
        rep += buf;
    }
    CPU::Cpu tmp;
    std::memcpy(tmp.r, r, sizeof tmp.r);
    rep += "  backtrace:\n" + backtrace(tmp);
    rep += crashClues(why, insn32At(r[15], c.thumb), c.thumb);
    return rep;
}

namespace {
std::string quote(const std::string& value) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') out << '\\' << char(c);
        else if (c < 32 || c >= 127) out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(c);
        else out << char(c);
    }
    return out.str() + '"';
}
}

void Process::captureCrash(const CPU::Cpu& c, const std::string& kind, const std::string& detail) {
    std::copy(c.r, c.r + 16, crashRegisters_.begin());
    crashKind_ = kind;
    crashDetail_ = detail;
    // HLE PCs are host-dispatch slots, not stable image offsets. Use the guest caller.
    const uint32_t pc = engine_->isHleAddress(c.r[15] & ~1u) ? c.r[14] : c.r[15];
    crashLocation_ = fs::path(executablePath_).filename().string() + "+" + (pc ? std::to_string((pc & ~1u) - image_.headerAddr) : "unavailable");
    // Do not hash caller descriptions: their absolute addresses vary with image placement.
    const auto end = detail.find(" (called from ");
    const std::string key = kind + "\n" + crashLocation_ + "\n" + detail.substr(0, end);
    unsigned char digest[20];
#if defined(__APPLE__)
    CC_SHA1(key.data(), CC_LONG(key.size()), digest);
#elif defined(HVM_HAVE_OPENSSL)
    SHA1(reinterpret_cast<const unsigned char*>(key.data()), key.size(), digest);
#else
    const auto bytes = hvmDigest(1, key);
    std::copy(bytes.begin(), bytes.end(), digest);
#endif
    std::ostringstream hash;
    for (int i = 0; i < 6; ++i) hash << std::hex << std::setw(2) << std::setfill('0') << unsigned(digest[i]);
    crashSignature_ = hash.str();
}

// How many of each thread's most recent calls a crash bundle keeps (the ring itself holds 256).
static constexpr size_t kCrashBundleRingEntries = 64;

std::string Process::callRingJson(size_t perThread) {
    std::vector<GuestThread*> list{mainThread_};
    {
        std::lock_guard<std::mutex> lk(threadsMu_);
        // Finished workers stay: the thread that crashed is marked finished before the bundle is written.
        for (auto& [k, t] : threads_) list.push_back(t.get());
    }
    std::sort(list.begin() + 1, list.end(), [](const GuestThread* a, const GuestThread* b) { return a->id < b->id; });
    SupportRegistry& support = supportRegistry(*this);
    std::ostringstream out;
    out << "[";
    bool firstThread = true;
    for (GuestThread* t : list) {
        const Diag::ThreadCallRing* ring = t->cpu.call_ring.load(std::memory_order_acquire);
        if (!ring) continue;   // the thread never made a host call
        const auto snapshot = ring->snapshot(perThread);   // total and calls from one read of the ring head
        out << (firstThread ? "" : ",") << "{\"thread\":" << t->id << ",\"total\":" << snapshot.total << ",\"calls\":[";
        firstThread = false;
        bool firstCall = true;
        for (const auto& r : snapshot.calls) {
            const char* kind = r.kind == Diag::CallKind::Hle ? "hle" : r.kind == Diag::CallKind::ObjC ? "objc" : r.kind == Diag::CallKind::Gl ? "gl" : "none";
            // Only HLE entries carry a name today; ObjC and GL entries are not pushed yet.
            const std::string name = r.kind == Diag::CallKind::Hle ? hleFunctionName(r.id) : std::string();
            // The registry is keyed by the raw engine symbol; `name` is demangled for display only.
            const std::string symbol = r.kind == Diag::CallKind::Hle ? engine_->hleName(r.id) : std::string();
            out << (firstCall ? "" : ",") << "{\"seq\":" << r.seq << ",\"kind\":\"" << kind << "\",\"name\":" << quote(name);
            firstCall = false;
            // A function that was declared Stub/Approx/Unavailable says so; an undeclared one gets no status
            // (missing metadata never means Real).
            if (!symbol.empty()) {
                if (const auto rec = support.find(symbol)) out << ",\"status\":\"" << supportStatusName(rec->status) << "\"";
            }
            out << "}";
        }
        out << "]}";
    }
    out << "]";
    return out.str();
}

std::string Process::crashBundle() {
    if (!crashed_) return "null";
    std::ostringstream out;
    std::string summary = crashReport_.substr(0, crashReport_.find('\n'));
    const auto missing = crashDetail_.find("Missing function: ");
    if (missing != std::string::npos) {
        auto name = crashDetail_.substr(missing + 18);
        name = name.substr(0, name.find(" (called from "));
        summary = "This game needs " + name + ", which HydrogenVM does not support yet.";
    }
    out << "{\"signature\":" << quote(crashSignature_) << ",\"exceptionKind\":" << quote(crashKind_)
        << ",\"location\":" << quote(crashLocation_) << ",\"detail\":" << quote(crashDetail_)
        << ",\"summary\":" << quote(summary)
        << ",\"report\":" << quote(crashReport_) << ",\"bundleId\":" << quote(infoPlist_ ? infoPlist_->getString("CFBundleIdentifier") : "")
        << ",\"appVersion\":" << quote(infoPlist_ ? infoPlist_->getString("CFBundleShortVersionString") : "")
        << ",\"executableSHA256\":" << quote(executableHash_) << ",\"host\":{\"pageSize\":" << sysconf(_SC_PAGESIZE)
        << ",\"emulatorCommit\":" << quote(HVM_COMMIT) << "},\"registers\":[";
    for (size_t i = 0; i < crashRegisters_.size(); ++i) out << (i ? "," : "") << crashRegisters_[i];
    out << "],\"backtrace\":[";
    // Walk only once execution has stopped; the watchdog has no safe register snapshot.
    CPU::Cpu c{};
    std::copy(crashRegisters_.begin(), crashRegisters_.end(), c.r);
    std::istringstream trace(backtrace(c));
    bool first = true;
    for (std::string line; std::getline(trace, line);) {
        out << (first ? "" : ",") << quote(line); first = false;
    }
    out << "],\"unimplementedImports\":[";
    for (size_t i = 0; i < unimplementedImports_.size(); ++i) out << (i ? "," : "") << quote(unimplementedImports_[i]);
    out << "],\"logs\":[";
    {
        std::lock_guard<std::mutex> lk(logRingMu_);
        for (size_t i = 0; i < logRing_.size(); ++i) out << (i ? "," : "") << quote(logRing_[i]);
    }
    out << "],\"runtimeMemorySamples\":" << memorySamplesJson() << ",\"fileHistory\":[";
    {
        std::lock_guard<std::mutex> lk(fileRingMu_);
        for (size_t i = 0; i < fileRing_.size(); ++i) {
            const auto& f = fileRing_[i];
            out << (i ? "," : "")
                << "{\"path\":" << quote(f.path)
                << ",\"api\":" << quote(f.api)
                << ",\"hostResult\":" << f.hostResult
                << ",\"size\":" << f.size
                << ",\"bytesRead\":" << f.bytesRead
                << ",\"isOpen\":" << (f.isOpen ? "true" : "false") << "}";
        }
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - perf_.origin).count();
    out << "],\"callRing\":" << callRingJson(kCrashBundleRingEntries) << ",\"perf\":{" << perfJson(perf_, wall, guestInstructions(), engine_->stats().blocks_decoded) << "}}";
    return out.str();
}

// ------------------------------------------------------------- microphone ---

void Process::pushMicrophone(const float* mono, size_t frames, double rate) {
    if (!mono || !frames || !(rate > 0)) return;
    std::lock_guard<std::mutex> lk(micMu_);
    micRate_ = rate;
    mic_.insert(mic_.end(), mono, mono + frames);
    for (size_t i = 0; i < frames; ++i) micPeak_ = std::max(micPeak_, mono[i] < 0 ? -mono[i] : mono[i]);
    micReceived_ += frames;
    // Keep at most a second: a recording queue that fell behind starts from "now".
    const size_t cap = size_t(rate);
    if (mic_.size() > cap) { mic_.erase(mic_.begin(), mic_.begin() + std::ptrdiff_t(mic_.size() - cap)); micPos_ = 0; }
}

void Process::pullMicrophone(float* out, size_t frames, double rate) {
    std::lock_guard<std::mutex> lk(micMu_);
    const double step = rate > 0 ? micRate_ / rate : 1;
    for (size_t i = 0; i < frames; ++i) {
        const size_t at = size_t(micPos_);
        if (at + 1 < mic_.size()) {
            const double t = micPos_ - double(at);
            out[i] = float(mic_[at] * (1 - t) + mic_[at + 1] * t);
            micPos_ += step;
        } else {
            out[i] = 0;   // not captured (yet): silence
            ++micStarved_;
        }
    }
    // Every few seconds while the app records: what the phone's microphone delivered. Silence or
    // a starved queue here tells a recording problem from one in the app.
    const auto now = std::chrono::steady_clock::now();
    if (micReported_ == std::chrono::steady_clock::time_point{}) micReported_ = now;
    else if (now - micReported_ >= std::chrono::seconds(3)) {
        logf(LogLevel::Info, "Microphone: %llu frames received at %.0f Hz, loudest %.3f; %llu frames asked for before they arrived",
             (unsigned long long)micReceived_, micRate_, double(micPeak_), (unsigned long long)micStarved_);
        micReported_ = now;
        micPeak_ = 0;
        micReceived_ = micStarved_ = 0;
    }
    const size_t used = std::min(mic_.size(), size_t(micPos_));
    mic_.erase(mic_.begin(), mic_.begin() + std::ptrdiff_t(used));
    micPos_ -= double(used);
}

void Process::microphoneUser(bool start) {
    bool notify = false, on = false;
    {
        std::lock_guard<std::mutex> lk(micMu_);
        const int before = micUsers_;
        micUsers_ = std::max(0, micUsers_ + (start ? 1 : -1));
        notify = (before == 0) != (micUsers_ == 0);
        on = micUsers_ > 0;
        if (notify && !on) { mic_.clear(); micPos_ = 0; }
    }
    if (notify) {
        log(LogLevel::Info, on ? "Microphone: the app started recording" : "Microphone: recording stopped");
        if (cfg_.microphone) cfg_.microphone(on);
    }
}

void Process::vibrate(const Vibration& v) {
    if (cfg_.vibrate && !stopping() && !backgrounded()) cfg_.vibrate(v);
}

// ------------------------------------------------- the device a game sees ---

bool Process::tablet() const {
    const Plist::Value* family = infoPlist_ ? infoPlist_->get("UIDeviceFamily") : nullptr;
    if (!family) return false;
    const auto isPad = [](const Plist::Value& v) { return v.type == Plist::Value::Type::Integer && v.i == 2; };
    if (family->type != Plist::Value::Type::Array) return isPad(*family);
    bool only = !family->array.empty(), also = false;
    for (const auto& v : family->array) {
        only = only && v && isPad(*v);
        also = also || (v && (isPad(*v) || (v->type == Plist::Value::Type::String && v->s == "2")));
    }
    return only || (also && cfg_.tabletVersion);
}

// ------------------------------------------------------------ diagnostics ---

uint64_t Process::recordFileOpen(const std::string& path, const std::string& api, int hostResult, int64_t size, int64_t bytesRead, bool isOpen) {
    // HVM_FILE_TRACE=1: every open and lookup on stderr (bench diagnosis of what an app loads).
    static const bool trace = std::getenv("HVM_FILE_TRACE") != nullptr;
    if (trace) std::fprintf(stderr, "[file-trace] %s %s -> %s%lld\n", api.c_str(), path.c_str(), hostResult ? "errno " : "size ", (long long)(hostResult ? hostResult : size));
    std::lock_guard<std::mutex> lk(fileRingMu_);
    if (fileRing_.size() >= 32) fileRing_.pop_front();
    const uint64_t h = ++nextFileHandle_;
    fileRing_.push_back({h, path, api, hostResult, size, bytesRead, isOpen});
    return h;
}

void Process::updateFileRead(uint64_t handle, int64_t bytesRead) {
    if (!handle) return;
    std::lock_guard<std::mutex> lk(fileRingMu_);
    for (auto& r : fileRing_) {
        if (r.handle == handle) { r.bytesRead = bytesRead; break; }
    }
}

void Process::recordFileClose(uint64_t handle) {
    if (!handle) return;
    std::lock_guard<std::mutex> lk(fileRingMu_);
    for (auto& r : fileRing_) {
        if (r.handle == handle) { r.isOpen = false; break; }
    }
}

std::vector<Process::FileRecord> Process::fileRing() const {
    std::lock_guard<std::mutex> lk(fileRingMu_);
    return std::vector<FileRecord>(fileRing_.begin(), fileRing_.end());
}

void Process::log(LogLevel lvl, const std::string& msg) const {
    {
        std::lock_guard<std::mutex> lk(logRingMu_);
        std::istringstream lines(msg);
        for (std::string line; std::getline(lines, line);) {
            if (logRing_.size() == 2000) logRing_.pop_front();
            logRing_.push_back(line.substr(0, 4096));
            CPU::Engine::recordLogLineAsyncSafe(line.data(), line.size());   // for host-fault diagnostics
        }
    }
    if (cfg_.log) { cfg_.log(lvl, msg); return; }
    const char* tag = lvl == LogLevel::Error ? "[error] " : lvl == LogLevel::Warning ? "[warn] " : lvl == LogLevel::Debug ? "[debug] " : "";
    if (lvl == LogLevel::GuestStdout) { std::fwrite(msg.data(), 1, msg.size(), stdout); std::fflush(stdout); return; }
    if (lvl == LogLevel::GuestStderr) { std::fwrite(msg.data(), 1, msg.size(), stderr); return; }
    std::fprintf(stderr, "%s%s\n", tag, msg.c_str());
}

void Process::logf(LogLevel lvl, const char* fmt, ...) const {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log(lvl, buf);
}

void Process::reportMissing(const std::string& what) {
    // Every call is recorded (T2a, #257): count, time since launch, and on the first call of a name the
    // guest caller and backtrace. The log line below stays once per name.
    missingApis_.hit(what, std::chrono::duration<double>(std::chrono::steady_clock::now() - perf_.origin).count(),
                     [this](MissingApiLog::Site& s) {
                         const CPU::Cpu& cpu = currentThread().cpu;
                         s.callerPc = cpu.r[CPU::kLR];
                         s.caller = describeAddress(s.callerPc);
                         s.backtrace = MissingApiLog::splitLines(backtrace(cpu, int(MissingApiLog::kMaxFrames) - 2));
                     });
    {
        std::lock_guard<std::mutex> lk(missingMu_);
        if (!missing_.insert(what).second) return;
    }
    log(LogLevel::Warning, "Missing: " + what);
}

void Process::reportDefaulted(const std::string& what) {
    std::string caller;
    defaultedApis_.hit(what, std::chrono::duration<double>(std::chrono::steady_clock::now() - perf_.origin).count(),
                       [this, &caller](MissingApiLog::Site& s) {
                           const CPU::Cpu& cpu = currentThread().cpu;
                           s.callerPc = cpu.r[CPU::kLR];
                           s.caller = describeAddress(s.callerPc);
                           if (s.callerPc) caller = s.caller;   // a host-side caller (a pool drain) has no guest address
                           s.backtrace = MissingApiLog::splitLines(backtrace(cpu, int(MissingApiLog::kMaxFrames) - 2));
                       });
    {
        std::lock_guard<std::mutex> lk(missingMu_);
        if (!defaulted_.insert(what).second) return;
    }
    log(LogLevel::Warning, "Defaulted: " + what + (caller.empty() ? "" : " (from " + caller + ")"));
}

uint64_t Process::mainThreadInstructions() const {
    if (!mainThread_) return 0;
    CPU::ThreadProgressSnapshot snap;
    if (mainThread_->cpu.progress.snapshot(snap)) return snap.instructions;
    return mainThread_->cpu.insn_count.load(std::memory_order_relaxed);
}
uint64_t Process::guestInstructions() {
    std::lock_guard<std::mutex> lk(threadsMu_);
    uint64_t n = 0;
    bool sawMain = false;
    for (auto& [k, t] : threads_) { n += t->cpu.insn_count; sawMain |= t.get() == mainThread_; }
    if (mainThread_ && !sawMain) n += mainThread_->cpu.insn_count;
    return n;
}

std::vector<std::string> Process::missingSymbols() const {
    std::lock_guard<std::mutex> lk(missingMu_);
    return {missing_.begin(), missing_.end()};
}

std::string Process::hleFunctionName(uint32_t index) const { return demangle(engine_->hleName(index)); }
std::function<void(CPU::Cpu&)> Process::hostFunctionFor(const std::string& symbol) const {
    const auto addr = lookupSymbol(symbol);
    if (!addr || !engine_->isHleAddress(*addr & ~1u)) return {};
    return engine_->hleFunction(engine_->hleIndex(*addr & ~1u));
}

std::string Process::describeAddress(uint32_t addr) const {
    char buf[32];
    if (engine_->isHleAddress(addr & ~1u)) return "[HydrogenVM] " + demangle(engine_->hleName(engine_->hleIndex(addr & ~1u)));
    std::snprintf(buf, sizeof buf, "0x%08x", addr);
    std::string s = image_.symbolicate(addr & ~1u);
    for (const auto& segment : image_.segments) {
        if ((addr & ~1u) >= segment.vmaddr && (addr & ~1u) - segment.vmaddr < segment.vmsize) {
            s = fs::path(executablePath_).filename().string() + "+" + std::to_string((addr & ~1u) - image_.headerAddr) + " " + s;
            break;
        }
    }
    if (s.empty()) {
        for (const auto& dylib : guestDylibs_) {
            for (const auto& segment : dylib.segments) {
                if ((addr & ~1u) >= segment.vmaddr && (addr & ~1u) - segment.vmaddr < segment.vmsize) {
                    const std::string sym = dylib.symbolicate(addr & ~1u);
                    s = fs::path(dylib.path).filename().string() + "+" + std::to_string((addr & ~1u) - dylib.headerAddr) + (sym.empty() ? "" : " " + sym);
                    break;
                }
            }
            if (!s.empty()) break;
        }
    }
    return s.empty() ? std::string(buf) : std::string(buf) + " " + demangle(s);
}

std::string Process::backtrace(const CPU::Cpu& c, int maxFrames) const {
    std::string out = "    " + describeAddress(c.r[15]) + "\n";
    if (!engine_->isHleAddress(c.r[14] & ~1u)) out += "    " + describeAddress(c.r[14]) + "\n";
    uint32_t fp = c.r[7];
    for (int i = 0; i < maxFrames && fp && (fp & 3) == 0; ++i) {
        if (!mem_->isMapped(fp) || !mem_->isMapped(fp + 4)) break;
        const uint32_t next = mem_->read<uint32_t>(fp), lr = mem_->read<uint32_t>(fp + 4);
        if (!lr) break;
        out += "    " + describeAddress(lr) + "\n";
        if (next <= fp) break;
        fp = next;
    }
    return out;
}

std::string perfJson(const Process::Perf& pf, double wall, uint64_t insns, uint64_t blocksDecoded) {
    const uint64_t frames = pf.frames.load();
    const uint64_t presented = pf.framesPresented.load();
    const uint64_t ttff = pf.timeToFirstFrameNs.load();
    std::ostringstream f;
    f << "    \"wallSeconds\": " << wall << ",\n";
    f << "    \"guestInstructions\": " << insns << ",\n";
    f << "    \"guestMIPS\": " << (wall > 0 ? double(insns) / 1e6 / wall : 0) << ",\n";
    f << "    \"blocksDecoded\": " << blocksDecoded << ",\n";
    f << "    \"frames\": " << frames << ",\n";
    f << "    \"framesPresented\": " << presented << ",\n";
    f << "    \"gameSwaps\": " << pf.gameSwaps.load() << ",\n";
    f << "    \"avgFrameMs\": " << (frames ? double(pf.frameNs.load()) / 1e6 / double(frames) : 0) << ",\n";
    f << "    \"avgCompositeMs\": " << (presented ? double(pf.compositeNs.load()) / 1e6 / double(presented) : 0) << ",\n";
    f << "    \"presentWaitMs\": " << double(pf.presentWaitNs.load()) / 1e6 << ",\n";
    f << "    \"presentCalls\": " << pf.presentCalls.load() << ",\n";
    f << "    \"presentCallMs\": " << double(pf.presentCallNs.load()) / 1e6 << ",\n";
    f << "    \"maxFrameMs\": " << double(pf.maxFrameNs.load()) / 1e6 << ",\n";
    f << "    \"slowFrames\": " << pf.slowFrames.load() << ",\n";
    f << "    \"p50FrameMs\": " << double(pf.frameTimes.percentile(50)) / 1e6 << ",\n";
    f << "    \"p95FrameMs\": " << double(pf.frameTimes.percentile(95)) / 1e6 << ",\n";
    f << "    \"p99FrameMs\": " << double(pf.frameTimes.percentile(99)) / 1e6 << ",\n";
    f << "    \"timeToFirstFrameMs\": " << (ttff == ~uint64_t{0} ? 0.0 : double(ttff) / 1e6) << "\n";
    return f.str();
}

int Process::linkedSdkMajor() const {
    if (!infoPlist_) return 0;
    const std::string sdk = infoPlist_->getString("DTSDKName");   // e.g. "iphoneos3.1"
    size_t i = 0;
    while (i < sdk.size() && !std::isdigit(uint8_t(sdk[i]))) ++i;
    return i < sdk.size() ? std::atoi(sdk.c_str() + i) : 0;
}

} // namespace Hydrogen::Runtime
