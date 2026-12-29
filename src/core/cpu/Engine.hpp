// HydrogenVM — execution engine: block cache, dispatcher, HLE table,
// host→guest calls.
//
// Threading: any number of host threads may run guest code at once, each
// with its own Cpu. Decoding is serialised by a mutex; block lookups go through
// a per-Cpu cache, and block links are published with atomics. flushCache()
// and invalidateRange() must only be called while no guest code is running.
#pragma once
#include "BlockCache.hpp"
#include "Cpu.hpp"
#include "StoreForms.hpp"
#include "../memory/GuestArena.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Hydrogen::CPU {

// Thrown by Engine::callGuest when the called guest code doesn't return
// normally (fault, undefined instruction, stop request, …). Caught by the
// engine around every HLE call and turned into a Cpu exit, so it unwinds
// whole nested host/guest call chains back to the outermost run().
struct GuestFault : std::runtime_error {
    Exit     exit;
    uint32_t info;
    uint32_t pc;
    uint32_t thumb;
    GuestFault(Exit e, uint32_t i, uint32_t p, uint32_t t, const std::string& what)
        : std::runtime_error(what), exit(e), info(i), pc(p), thumb(t) {}
};

// Registers of the innermost guest frame that failed, captured before
// callGuest unwinds (so crash reports show where the guest really died).
struct FaultSnapshot {
    bool valid = false;
    uint32_t r[16] = {};
    uint32_t thumb = 0, cpsr = 0;
    Exit exit = Exit::None;
    uint32_t info = 0;
};

class BlockBuilder;

class Engine {
public:
    using HleFn = std::function<void(Cpu&)>;
    using FastHleFn = bool (*)(Cpu& c, void* ctx, uint32_t& target);

    explicit Engine(Memory::GuestArena& mem);
    ~Engine();

    Memory::GuestArena& memory() { return mem_; }

    // Register a host function. Returns the guest address that, when branched
    // to (in either ARM or Thumb state), calls `fn` and then returns to LR.
    // `fn` may call hleJump() to continue somewhere other than LR, set
    // `cpu.exit` to stop, or throw (reported as Exit::HostError).
    uint32_t registerHle(std::string name, HleFn fn);
    // A fast path for a host function, tried by the HLE op before the full call. It runs inside guest
    // code (no thread-state bookkeeping, no suspension point), so it must be short, must not block or
    // call guest code, and returns false to fall back to the full call. On success, target is an
    // IMP to dispatch or zero to return to the caller. objc_msgSend uses it for
    // cached (class, selector) -> IMP hits. Set it before guest code runs.
    void setFastHle(uint32_t index, FastHleFn fn, void* ctx) { hle_[index].fast = fn; hle_[index].fastCtx = ctx; }
    bool tryFastHle(Cpu& c, uint32_t index) {
        const HleEntry& h = hle_[index];
        if (!h.fast) return false;
        auto* ring = c.call_ring.load(std::memory_order_relaxed);
        if (!ring || c.async_pending.load(std::memory_order_acquire)) return false;
        uint32_t target = 0;
        if (!h.fast(c, h.fastCtx, target)) return false;
        // A cached send is still a host entry in crash reports and replay checkpoints.
        ring->push(Diag::CallKind::Hle, index);
        if (target) {
            if (isHleAddress(target)) callHle(&c, hleIndex(target));
            else hleJump(c, target);
        }
        return true;
    }
    // Called before the instruction at an address, which then begins a block of its own (not inside a Thumb IT
    // block). A few put a register right for one known game; the rest only look. Configure before
    // decoding/running any code; cached links must not be changed under runners.
    using EntryObserver = std::function<void(uint32_t, Cpu&)>;
    void observeEntry(uint32_t address, EntryObserver observer);
    void notifyEntry(Cpu& cpu, uint32_t address) noexcept;
    const std::string& hleName(uint32_t index) const { return hle_[index].name; }
    uint32_t hleCount() const { return hleCount_.load(std::memory_order_acquire); }
    const HleFn& hleFunction(uint32_t index) const { return hle_[index].fn; }
    bool isHleAddress(uint32_t addr) const {
        if (addr >= 0xFFFF0F00u && addr < 0xFFFF1000u) return false;
        return addr >= Memory::GuestArena::kHleBase &&
               (addr - Memory::GuestArena::kHleBase) / 4 < hleCount_.load(std::memory_order_acquire);
    }
    uint32_t hleIndex(uint32_t addr) const { return (addr - Memory::GuestArena::kHleBase) / 4; }

    // From inside an HLE function: continue at `target` (bit0 = Thumb) instead
    // of returning to LR. Registers are passed through unchanged.
    static void hleJump(Cpu& c, uint32_t target) { c.r[kTmp3] = target; }

    // Called when guest code faults inside runToExit (a call into the guest). If it
    // returns true it has redirected `cpu` (a guest signal handler ran and may
    // have changed the registers) and execution continues; false reports the fault.
    using FaultHook = std::function<bool(Cpu&, Exit)>;
    void setFaultHook(FaultHook h) { faultHook_ = std::move(h); }

    // Run guest code on `cpu` starting at cpu.r[15] (cpu.thumb selects state)
    // until something exits or `budget` guest instructions have retired.
    Exit run(Cpu& cpu, int64_t budget = INT64_MAX);

    // Call a guest function from host code (typically from inside an HLE
    // function) on the same Cpu, AAPCS/iOS style: the first four 32-bit
    // arguments in r0-r3, the rest on the stack. Returns r0 | r1 << 32. The
    // Cpu's state is saved and restored around the call. Throws GuestFault if
    // the callee doesn't return normally.
    uint64_t callGuest(Cpu& cpu, uint32_t fn, std::initializer_list<uint32_t> args);
    uint64_t callGuest(Cpu& cpu, uint32_t fn, const uint32_t* args, size_t nargs);

    // Ask every Cpu running on this engine to stop at its next time-slice
    // boundary (Engine::run returns Exit::Halt; callGuest throws).
    void requestStop() { stop_.store(true, std::memory_order_relaxed); }
    bool stopRequested() const { return stop_.load(std::memory_order_relaxed); }
    // Time slice used by callGuest and by runToExit between stop checks.
    static constexpr int64_t kSlice = 2'000'000;

    // Thread suspension (thread_suspend / thread_resume). suspend() returns once
    // the target has stopped running guest code; it stays stopped until resume().
    void suspend(Cpu& target);
    void resume(Cpu& target);
    // Standing still. Between beginRest() and endRest() a thread only waits, although it is inside a host function. While
    // another one holds still, endRest() doesn't return, and neither does park(), not even when the game is closed. So who
    // does that, and then finds every other Cpu `parked` or `resting`, may look at what no lock guards. Not for long.
    void beginRest(Cpu& c) { c.resting.store(true, std::memory_order_seq_cst); }
    void endRest(Cpu& c);
    void holdStill(Cpu& self);
    void letGo(Cpu& self);
    // Marks `c` as running guest code, parking first while it is suspended.
    void enterGuest(Cpu& c) {
        c.in_guest.store(true, std::memory_order_seq_cst);
        // park() returns with in_guest already true (set under suspendMu_), but a new suspension may have begun
        // meanwhile, so check again rather than assuming the thread may run.
        while (__builtin_expect(c.suspend_count.load(std::memory_order_seq_cst) != 0, 0) && !stopRequested()) park(c);
        // Registers are sampled only now: while suspended, thread_set_state may rewrite c.r[], and a suspender
        // only touches them once in_guest is false, which park() guarantees until the thread is resumed.
        c.recordFaultRegisters(c.r[kPC]);
        if (c.fault_state) c.fault_state->inGuest.store(true, std::memory_order_relaxed);
        c.publishProgress(true);
    }

    // Run until an exit other than Budget (checking for stop requests).
    Exit runToExit(Cpu& cpu);

    // Discard all decoded blocks. Must not be called while any Cpu is running.
    void flushCache();
    // Discard blocks overlapping [addr, addr+size). Same restriction.
    void invalidateRange(uint32_t addr, uint32_t size);
    // Drops a Cpu's block lookup cache (indirect branches read it without checking the
    // cache generation). Only for a Cpu that is not running guest code.
    void resetFastCache(Cpu& c);
    // Whether any decoded block overlaps [addr, addr+size) (safe while guest code runs).
    bool hasBlocksIn(uint32_t addr, uint32_t size);
    // Drops just the blocks over [addr, addr+size) (rewritten code, e.g. a JIT patching its own
    // output): links and caches that still reach them are sent on to fresh blocks. Only while
    // no other thread runs guest code; HLE blocks are never dropped.
    void retireRange(uint32_t addr, uint32_t size);

    // A guest SVC (system call instruction). The handler runs on the guest thread between
    // blocks, with pc already past the instruction; it returns true to go on running, false to
    // stop with Exit::Svc as before (no handler: always stop).
    using SvcHandler = std::function<bool(Cpu&, uint32_t imm)>;
    void setSvcHandler(SvcHandler h) { svcHandler_ = std::move(h); }
    // Runs on a thread whose Cpu::async_pending is set, outside guest code (see Cpu).
    using SafepointHook = std::function<void(Cpu&)>;
    void setSafepointHook(SafepointHook h) { safepointHook_ = std::move(h); }
    // Runs the hook now if this Cpu has something pending (from a host wait). May throw GuestFault.
    void runSafepoint(Cpu& c) { if (safepointHook_ && c.async_pending.load(std::memory_order_acquire)) safepointHook_(c); }

    // "Rule hunter": what in the game's program changes a number. While something is watched, every instruction that may
    // store is followed by a look at it. A site is one instruction whose stores are told, before and after.
    struct Watched { uint32_t addr = 0; uint8_t size = 4; };
    static constexpr size_t kMostWatched = 16;
    class StoreListener {
    public:
        virtual ~StoreListener() = default;
        // `pc` is the instruction, | 1 for Thumb. 0: it was no instruction of the game, but one of our functions.
        virtual void watchedChanged(Cpu& c, uint32_t pc, size_t which, uint64_t before, uint64_t after) = 0;
        // Returns what should stand there in the end.
        virtual uint64_t stored(Cpu& c, uint32_t site, uint32_t addr, uint8_t size, uint64_t before, uint64_t after) = 0;
    };
    // All of these only while no thread runs guest code, as for retireRange(). Sites are addresses, | 1 for Thumb.
    void listenToStores(StoreListener* listener) { storeListener_ = listener; }
    void watchStores(const std::vector<Watched>& places);        // none: no more
    uint64_t storeRuns(uint32_t pc) const;                       // how often one that changed something ran since then
    void setStoreSites(const std::vector<uint32_t>& sites);
    std::optional<StoreForm> storeAt(uint32_t site) const;       // nothing: that one can't be a site
    // From IR handlers.
    void storeMayHaveChanged(Cpu& c, uint32_t pc);
    void beforeSite(Cpu& c, const Op* op);
    void afterSite(Cpu& c);

    // Called from IR handlers.
    const Op* enterBlock(Cpu* c, uint32_t key);
    void      callHle(Cpu* c, uint32_t index);

    // Per host thread; Process clears it before running and reads it after a failure.
    static FaultSnapshot& lastFault();
    static void captureFault(const Cpu& c, Exit e);

    // Details for the most recent Exit::HostError (per host thread).
    static const std::string& lastHostError();
    static void setLastHostError(std::string s);

    // Host-fault diagnostics (signal handler): the last log lines and every
    // guest thread's state, written with async-signal-safe calls to this fd
    // (default stderr; the iPhone app points it at a file for the crash report).
    static void recordLogLineAsyncSafe(const char* data, size_t len);
    static void setFaultReportFd(int fd);

    struct Stats { uint64_t blocks_decoded = 0, guest_insns_decoded = 0, ops_emitted = 0; };
    Stats stats() const { std::lock_guard<std::mutex> lk(mu_); return stats_; }

    // Persistent decoded-block cache (Phase E1). Pure Op data + source-byte hashes,
    // no host pointers. Loaded lazily and verified against live guest bytes on first use.
    size_t loadBlockCache(const std::string& path);
    size_t saveBlockCache(const std::string& path);
    BlockCacheStats blockCacheStats() const { std::lock_guard<std::mutex> lk(mu_); return diskCacheStats_; }

private:
    void recordHleState(Cpu& c, uint32_t index, bool sampleRegisters = true);
    size_t faultArenaSlot_ = size_t(-1);
    FaultHook faultHook_;
    void park(Cpu& c);
    std::mutex suspendMu_;
    std::condition_variable suspendCv_;
    std::atomic<uint32_t> still_{0};   // how many hold still
    Block* lookupOrDecode(uint32_t key);
    // Guest address of the instruction that faulted: the op of the current block whose handler holds
    // the faulting host instruction (narrowed by the ops the host registers point at), or the block
    // start when that is not unique.
    uint32_t faultPc(const Cpu& c, const uintptr_t* regs, int nregs, uintptr_t hostPc);
    std::unique_ptr<Block> decodeBlock(uint32_t key);
    void decodeArmBlock(Block& b, uint32_t pc);
    void decodeThumbBlock(Block& b, uint32_t pc);
    bool beforeStore(BlockBuilder& bb, uint32_t pc, bool thumb, uint32_t insn, uint32_t cond);   // true: a site
    void afterStore(BlockBuilder& bb, uint32_t pc, bool thumb, uint32_t insn, bool isSite);
    bool hasStores(uint32_t key, uint32_t end) const;
    std::unique_ptr<Block> retire(std::unique_ptr<Block> b);

    static constexpr size_t kMaxHle = Memory::GuestArena::kHleSize / 4;

    Memory::GuestArena& mem_;
    std::unordered_map<uint32_t, std::unique_ptr<Block>> blocks_;
    std::unordered_map<uint32_t, CachedBlock> diskCache_;
    BlockCacheStats diskCacheStats_{};
    std::vector<std::unique_ptr<Block>> retired_;   // retireRange: kept, links may reach them
    std::unordered_map<uint32_t, std::vector<uint32_t>> pageBlocks_;   // 4 KB page -> keys of blocks over it
    std::unordered_map<uint32_t, EntryObserver> entryObservers_;
    StoreListener* storeListener_ = nullptr;
    std::vector<Watched> watched_;       // these change only while nobody runs guest code
    std::array<std::atomic<uint64_t>, kMostWatched> watchedLast_{};
    std::unordered_set<uint32_t> storeSites_;
    bool storesTold_ = false;            // the blocks have looks after their stores. They stay when nothing is watched any more
    struct StoreRuns { std::atomic<uint32_t> pc{0}; std::atomic<uint32_t> n{0}; };
    std::array<StoreRuns, 256> storeRuns_;
    SvcHandler svcHandler_;
    SafepointHook safepointHook_;
    std::atomic<uint64_t> gen_{0};       // bumped by flushCache; invalidates per-Cpu caches
    mutable std::mutex mu_;

    struct HleEntry { std::string name; HleFn fn; FastHleFn fast = nullptr; void* fastCtx = nullptr; };
    std::vector<HleEntry> hle_;          // fixed capacity, never reallocated
    std::atomic<uint32_t> hleCount_{0};
    uint32_t returnStub_ = 0;            // LR used by callGuest
    std::atomic<bool> stop_{false};
    Stats stats_;
};

} // namespace Hydrogen::CPU
