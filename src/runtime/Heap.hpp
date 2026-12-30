// HydrogenVM — guest heap (malloc/free/realloc) managed from the host.
//
// Block bookkeeping lives on the host side, so guest heap corruption can't
// corrupt the allocator. Small sizes come from per-size-class free lists
// carved out of 64 KB runs; large blocks use a best-fit free map with
// coalescing. All blocks are 16-byte aligned. Thread-safe.
#pragma once
#include "core/memory/GuestArena.hpp"
#include <deque>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace Hydrogen::Runtime {

class Heap {
public:
    Heap(Memory::GuestArena& mem, uint32_t base, uint32_t limit);

    uint32_t alloc(uint32_t size);                 // 0 on failure
    uint32_t allocZeroed(uint32_t size);
    uint32_t allocAligned(uint32_t size, uint32_t align);
    void     free(uint32_t addr);                  // ignores 0 and unknown pointers (logs via callback)
    uint32_t realloc(uint32_t addr, uint32_t size);
    uint32_t blockSize(uint32_t addr) const;       // malloc_size(); 0 if not a heap block
    bool copyCStringWithinAllocation(uint32_t addr, const char* src, size_t chars);
    // `count` narrow bytes stored as wchar_t, plus the 4-byte NUL. The live
    // allocation must contain the whole span, and that check stays held
    // through the mapping lock and the write.
    bool copyWideWithinAllocation(uint32_t addr, const char* chars, size_t count);
    bool     owns(uint32_t addr) const { return addr >= base_ && addr < limit_; }

    // Address reservations (mmap without MAP_FIXED that reserves address space or asks for an
    // address): served from their own area at the top of the heap's range, where the address
    // asked for is granted when it is free, as the kernel does. Adobe AIR's garbage collector
    // grows its heap by reserving the range right after its last one, and needs it to be
    // contiguous. Returns 0 when there is no room. The area is taken from the top of the malloc
    // range on first use (kMapZoneSize), if malloc hasn't grown into it.
    uint32_t mapRegion(uint32_t hint, uint32_t size);
    // A MAP_FIXED mapping inside the area: marks the range used. False if addr is outside it.
    bool claimRegion(uint32_t addr, uint32_t size);
    // munmap of a range in the area (any part of a region). False if addr is outside it.
    bool unmapRegion(uint32_t addr, uint32_t size);
    static constexpr uint32_t kMapZoneSize = 256u << 20;

    // For someone who writes into a block now and then without owning it. A number that this block has for as long as it
    // lives, and that no other ever gets, also not at the same address: 0 unless all of `size` bytes at `addr` are in one
    // live block. `start` is where that begins.
    uint32_t track(uint32_t addr, uint32_t size, uint32_t& start);
    // Does `work` if that block is still alive, and nobody gives it back meanwhile. `work` must not come back to the heap.
    template <class Work> bool whileTracked(uint32_t start, uint32_t number, Work&& work) const {
        std::lock_guard<std::mutex> lk(mu_);
        const auto at = tracked_.find(start);
        if (at == tracked_.end() || at->second != number) return false;
        work();
        return true;
    }
    bool tracks(uint32_t start, uint32_t number) const { return whileTracked(start, number, [] {}); }

    struct Stats { uint64_t liveBytes = 0, liveBlocks = 0, committed = 0, badFrees = 0; };
    Stats stats() const;
    // Snapshot of currently live heap allocations as (guestAddr, byteSize) pairs.
    std::vector<std::pair<uint32_t, uint32_t>> liveBlocks() const;

private:
    static constexpr uint32_t kAlign = 16;
    static constexpr uint32_t kSmallMax = 2048;
    static constexpr uint32_t kClasses = kSmallMax / kAlign;
    static constexpr uint32_t kRunShift = 16;
    static constexpr uint32_t kRun = 1u << kRunShift;   // small runs are kRun-aligned from base_

    uint32_t bigAlloc(uint32_t size);              // size already rounded
    void     bigFree(uint32_t addr, uint32_t size);
    void     release(uint32_t addr, uint32_t size); // back to the free lists (caller holds mu_)
    void     ensureCommitted(uint32_t end);
    static uint32_t iosRoundedSize(uint32_t size);   // libmalloc's block size for a request
    uint32_t carveRun(uint32_t rounded);           // a fresh 64 KB run for one class; 0 if full
    // Small blocks: the class of the run holding addr and whether addr starts a live block.
    uint32_t smallClassAt(uint32_t addr) const {
        if (addr < base_ || addr >= top_) return 0;
        const uint32_t idx = (addr - base_) >> kRunShift;
        return idx < runClass_.size() ? runClass_[idx] * kAlign : 0;
    }
    bool smallLive(uint32_t addr) const {
        const uint32_t g = (addr - base_) >> 4;
        return (g >> 6) < smallLive_.size() && (smallLive_[g >> 6] >> (g & 63) & 1);
    }
    void setSmallLive(uint32_t addr, bool on) {
        const uint32_t g = (addr - base_) >> 4;
        if (on) smallLive_[g >> 6] |= uint64_t(1) << (g & 63);
        else smallLive_[g >> 6] &= ~(uint64_t(1) << (g & 63));
    }
    // The live block containing addr (interior pointers too); false if none.
    bool liveSpan(uint32_t addr, uint32_t& start, uint32_t& size) const;

    Memory::GuestArena& mem_;
    const uint32_t base_;
    uint32_t limit_;                               // lowered to zoneBase_ when the map area opens
    uint32_t zoneBase_ = 0, zoneEnd_ = 0;          // the address-reservation area, once open
    std::map<uint32_t, uint32_t> regions_;         // used ranges in it: start -> end
    uint32_t top_;                                 // bump pointer for fresh space
    uint32_t committed_;                           // [base_, committed_) is mapped
    std::vector<std::vector<uint32_t>> small_;     // free lists per class
    // A freed small block waits behind the last kReuseDelay freed blocks of its size before it is
    // handed out again. iOS rarely reuses a block at once, and games read memory they just freed:
    // Dead Space walks an EASTL hash table's old bucket array after the table regrew under it, which
    // worked on iOS and crashed 4 runs in 5 here when the very next allocation took that block.
    static constexpr size_t kReuseDelay = 64;
    std::vector<std::deque<uint32_t>> smallDelayed_;
    // The same for larger blocks up to kBigDelayMax bytes (a hash table's bucket array outgrows the
    // small sizes once a level has enough textures): at most kBigDelayCount blocks and
    // kBigDelayBytes in all wait; when an allocation would fail they are handed back at once.
    static constexpr uint32_t kBigDelayMax = 256 * 1024;
    static constexpr size_t kBigDelayCount = 64;
    static constexpr uint64_t kBigDelayBytes = 8ull << 20;
    std::deque<std::pair<uint32_t, uint32_t>> bigDelayed_;
    uint64_t bigDelayedBytes_ = 0;
    void flushBigDelayed();
    std::map<uint32_t, uint32_t> freeByAddr_;      // big free blocks: addr -> size
    std::multimap<uint32_t, uint32_t> freeBySize_; // size -> addr
    // Small blocks are tracked without per-block maps, which made every malloc/free cost a few
    // hundred ns of host allocation: each 64 KB run records its class, and a bitmap (one bit per
    // 16-byte granule) marks which blocks are live.
    std::vector<uint16_t> runClass_;               // per run: class (size / kAlign), 0 = not small
    std::vector<uint64_t> smallLive_;              // grown as runs are carved
    std::unordered_map<uint32_t, uint32_t> live_;  // big blocks: addr -> usable size (rounded)
    std::map<uint32_t, uint32_t> liveIntervals_;    // big blocks: ordered, for interior-pointer bounds
    // HVM_HEAP_QUARANTINE=N (a diagnostic): the last N freed blocks wait before they can be
    // handed out again. A game that reads memory after freeing it works on iOS, whose allocator
    // rarely reuses a block at once; if a crash goes away with this set, that is the cause.
    std::deque<std::pair<uint32_t, uint32_t>> quarantine_;
    size_t quarantineMax_ = 0;
    std::unordered_map<uint32_t, uint32_t> tracked_;   // start -> number, see track(). free() takes them out
    uint32_t lastTracked_ = 0;
    mutable std::mutex mu_;
    Stats stats_;
};

} // namespace Hydrogen::Runtime
