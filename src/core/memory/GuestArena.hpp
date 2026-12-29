// HydrogenVM — guest address space.
//
// The whole 32-bit guest address space is one contiguous host reservation, so a
// guest address converts to a host pointer with a single add (base + zext(addr)).
//
// Changes from the original handoff version:
//  * Commits are tracked per *host* page. iOS hosts use 16 KB pages while 32-bit
//    iOS binaries are laid out on 4 KB pages, so two guest segments routinely share
//    one host page. The old MapRegion re-mmap'd with MAP_FIXED on every call, which
//    silently zeroed data an earlier segment had already loaded into that page.
//  * Guest page permissions are tracked in software (4 KB granularity) and pushed
//    into host protections wherever a host page can express them: when every guest
//    page in a host page has the same permission (always on 4 KB hosts, nearly
//    always on 16 KB ones), the host page gets exactly that permission, so guest
//    loads and stores are checked by the MMU at no cost. A host page whose guest
//    pages disagree ("split") gets the union of their permissions. Execute implies
//    read on the host (ARMv7 has no execute-only pages; the decoder reads code).
//  * Host code (the runtime, the loader) may write to guest memory the guest made
//    read-only, as dyld and the kernel do on iOS. Such a write faults once; the fault
//    handler lifts that host page back to read/write and the write is retried
//    (liftHostFault). The page's guest permissions are re-applied at its next
//    map/protect. HVM_GUEST_PROT=0 turns host protection off (the old behaviour).
//  * Unaligned / type-punned access goes through memcpy (no UB).
//  * Faults on PROT_NONE pages are turned into guest faults by FaultGuard.
//  * Destruction keeps the 4 GB range reserved (PROT_NONE, no committed pages)
//    for the next GuestArena instead of munmapping it, so a batch run does not
//    re-reserve 4 GB between games. liveCount() still counts live arenas only.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <atomic>

namespace Hydrogen::Memory {

enum GuestProt : uint8_t {
    kProtNone  = 0,
    kProtRead  = 1,
    kProtWrite = 2,
    kProtExec  = 4,
    kProtRW    = kProtRead | kProtWrite,
    kProtRX    = kProtRead | kProtExec,
    kProtRWX   = kProtRead | kProtWrite | kProtExec,
    // Mapped but inaccessible (mmap/mprotect with PROT_NONE): isMapped() is true, no access bit is set.
    kProtReserved = 8,
};

class GuestArena {
public:
    static constexpr uint64_t kArenaSize      = 0x100000000ULL;   // 4 GB
    static constexpr uint32_t kGuestPageShift = 12;               // guest pages are 4 KB
    static constexpr uint32_t kGuestPageSize  = 1u << kGuestPageShift;
    static constexpr uint32_t kGuestPageCount = uint32_t(kArenaSize >> kGuestPageShift);

    // Region reserved for host-implemented (HLE) functions. Guest code reaching an
    // address in here is dispatched to C++ by address; nothing is ever decoded there.
    // The 256-byte window [0xFFFF0F00, 0xFFFF1000) is skipped by HLE allocation so
    // Linux ARMv7 kuser helpers ([vectors]) can live at their architectural addresses.
    static constexpr uint32_t kHleBase = 0xFFFF0000u;
    static constexpr uint32_t kHleSize = 0x00010000u;

    // Optional larger commit granularity for Linux tests of 16 KB hosts.
    explicit GuestArena(size_t hostPage = 0);
    ~GuestArena();
    GuestArena(const GuestArena&) = delete;
    GuestArena& operator=(const GuestArena&) = delete;

    uint8_t* base() const noexcept { return base_; }
    size_t   hostPageSize() const noexcept { return host_page_; }
    static uint32_t liveCount() noexcept;
    static bool waitForRelease(double timeoutSeconds = 5.0, uint32_t targetCount = 0) noexcept;
    // Mapped address space / host backing, not physically resident bytes.
    struct Stats { uint64_t mappedBytes = 0, committedHostBytes = 0; };
    Stats stats() const;
    // A ceiling on committed host memory (bench phone mode: the iPhone closes an app that uses
    // too much). Committing past it throws, ending the run with a clear message. 0: none.
    void setCommitBudget(uint64_t bytes) noexcept { budget_ = bytes; }
    uint64_t committedBytes() const noexcept { return committed_bytes_; }

    // Commit [addr, addr+size) with the given guest permissions. Safe to call on
    // ranges that overlap already-committed memory; existing contents are kept.
    void map(uint32_t addr, uint32_t size, uint8_t prot = kProtRW);
    // Decommit (contents discarded). Host pages still used by other guest pages stay.
    void unmap(uint32_t addr, uint32_t size);
    void protect(uint32_t addr, uint32_t size, uint8_t prot);

    // Fault handler support (async-signal-safe). When `hostAddr` lies in a committed page of a live
    // arena that host protection currently restricts, makes that host page read/write and returns
    // true, so the faulting host access can be retried. Only for faults outside guest code.
    static bool liftHostFault(uintptr_t hostAddr) noexcept;
    // True when `hostAddr` is in a committed host page of a live arena (async-signal-safe).
    static bool hostCommittedAt(uintptr_t hostAddr) noexcept;
    // Host pages lifted by liftHostFault, and host pages whose guest pages disagree.
    uint64_t liftedHostPages() const noexcept { return lifted_.load(std::memory_order_relaxed); }
    uint64_t splitHostPages() const;
    bool hostProtectionEnabled() const noexcept { return enforce_; }

    bool    isMapped(uint32_t addr) const noexcept { return prot_[addr >> kGuestPageShift] != kProtNone; }
    uint8_t protAt(uint32_t addr) const noexcept   { return prot_[addr >> kGuestPageShift]; }
    // Validate and perform a complete NUL-terminated write under the mapping
    // lock, so concurrent unmap cannot invalidate the check before the copy.
    bool copyCStringWritable(uint32_t addr, const char* src, size_t chars) noexcept;
    // Validate the whole guest range and copy under the mapping lock. No partial
    // write on failure; fault is the first non-writable byte in the range.
    bool copyInWritable(uint32_t addr, const void* src, size_t bytes, uint32_t& fault) noexcept;
    // The same for reading, from any thread: every page has to allow `prot`.
    bool copyOut(uint32_t addr, void* dst, size_t bytes, uint8_t prot) const noexcept;
    // Shows `look` the next pages that the guest may write to, at or after `from` and at most `limit` bytes, under the
    // mapping lock: (address, bytes, size, what follows). Returns where to go on; kArenaSize: the end.
    // Pages that the game asked for and never used are left out: all of them are zero, and on an iPhone just reading one
    // takes real memory for it, which the app never gets back.
    enum class After { Nothing, Bytes, Zeros };   // Bytes: at least 7 more can be read there. Zeros: a page never used, don't.
    uint64_t nextWritable(uint64_t from, uint32_t limit, const std::function<void(uint32_t, const uint8_t*, uint32_t, After)>& look) const;
    // For someone who writes there now and then without owning it. From here on these pages are followed, and what this
    // returns stands for what is mapped there now: see tracks().
    uint32_t track(uint32_t addr, uint32_t size);
    // Does `work` if nothing else was mapped there since then, and nobody does that meanwhile. What is unmapped can't be
    // read any more, so it's the next mapping that counts.
    template <class Work> bool whileTracked(uint32_t addr, uint32_t size, uint32_t since, Work&& work) const {
        std::lock_guard<std::mutex> lk(trackMu_);
        for (uint32_t page = addr >> kGuestPageShift; page <= (addr + size - 1) >> kGuestPageShift; ++page) {
            const auto at = tracked_.find(page);
            if (at == tracked_.end() || at->second > since) return false;
        }
        work();
        return true;
    }
    bool tracks(uint32_t addr, uint32_t size, uint32_t since) const { return whileTracked(addr, size, since, [] {}); }
    // Same lock as copyCStringWritable, for a wchar_t image: `count` guest
    // bytes expanded to 4-byte code units, plus a 4-byte NUL. Nothing is
    // stored unless every byte of that span is writable.
    bool copyWideWritable(uint32_t addr, const char* chars, size_t count) noexcept;

    // Find a free, page-aligned range of `size` bytes at or above `hint`.
    // Returns 0 on failure (address 0 is never handed out).
    uint32_t findFree(uint32_t size, uint32_t hint = 0x10000000u) const;

    template <typename T>
    __attribute__((always_inline)) T read(uint32_t a) const noexcept {
        T v; std::memcpy(&v, base_ + uint64_t(a), sizeof(T)); return v;
    }
    template <typename T>
    __attribute__((always_inline)) void write(uint32_t a, T v) noexcept {
        std::memcpy(base_ + uint64_t(a), &v, sizeof(T));
    }
    __attribute__((always_inline)) uint8_t* host(uint32_t a) const noexcept { return base_ + uint64_t(a); }
    // Null-preserving conversion, for passing guest pointers to host APIs.
    __attribute__((always_inline)) void* hostOrNull(uint32_t a) const noexcept { return a ? host(a) : nullptr; }
    // Host pointer -> guest address. Caller must ensure p lies in the arena.
    uint32_t guestAddr(const void* p) const noexcept {
        return uint32_t(static_cast<const uint8_t*>(p) - base_);
    }
    bool containsHost(const void* p) const noexcept {
        auto q = static_cast<const uint8_t*>(p);
        return q >= base_ && q < base_ + kArenaSize;
    }

    void copyIn(uint32_t dst, const void* src, size_t n)  { std::memcpy(host(dst), src, n); }
    void copyOut(void* dst, uint32_t src, size_t n) const { std::memcpy(dst, host(src), n); }

private:
    void commitHostPages(uint64_t first, uint64_t last);   // inclusive host-page indices
    void releaseHostPage(uint64_t idx);
    // Recompute and apply host protection for host pages [first, last]. Caller holds mu_.
    void applyHostProt(uint64_t first, uint64_t last);
    uint8_t hostProtFor(uint64_t idx, bool* split) const;

    uint8_t*             base_ = nullptr;
    size_t               host_page_ = 4096;
    std::vector<uint8_t> prot_;           // per guest page
    std::vector<uint8_t> host_committed_; // per host page
    // Per host page: the PROT_* bits it has now (read by the fault handler without the lock).
    std::vector<uint8_t> host_prot_;
    bool enforce_ = true;
    std::atomic<uint64_t> lifted_{0};
    uint64_t budget_ = 0;
    uint64_t committed_bytes_ = 0;
    mutable std::mutex   mu_;
    // By page: when it was mapped last. Only those that track() was asked about.
    std::unordered_map<uint32_t, uint32_t> tracked_;
    uint32_t             mappings_ = 0;
    mutable std::mutex   trackMu_;        // both of them. Before mu_
    void noteMapping(uint64_t first, uint64_t end);   // guest pages. Caller holds trackMu_
};

} // namespace Hydrogen::Memory
