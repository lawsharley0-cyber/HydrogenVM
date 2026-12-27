// Shared allocator regressions, separate from the actively edited GLES suite.
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>
#include "runtime/Process.hpp"
#include <cstdio>
#include <filesystem>
#include <unistd.h>

int main() {
    using namespace Hydrogen;
    using namespace Hydrogen::Runtime;
    int failed = 0, passed = 0;
    auto check = [&](bool ok, const char* name) {
        std::printf("%s %s\n", ok ? "ok" : "FAIL", name);
        ok ? ++passed : ++failed;
    };
    {
        Memory::GuestArena mem;
        Heap heap(mem, 0x10000000, 0x11000000);
        const auto before = heap.stats();
        bool rejected = true;
        for (uint32_t size : {0x7ffffff1u, 0xfffff000u, 0xfffffff0u, 0xffffffffu}) {
            for (uint32_t alignment : {4u, 16u, 32u, 4096u, 0x80000000u}) {
                const uint32_t p = heap.allocAligned(size, alignment);
                rejected &= p == 0;
                if (p) heap.free(p);
            }
        }
        const auto after = heap.stats();
        check(rejected && before.liveBytes == after.liveBytes && before.liveBlocks == after.liveBlocks &&
              before.committed == after.committed, "oversized aligned requests fail without heap mutation");
        check(heap.allocAligned(64, 0) == 0 && heap.allocAligned(64, 24) == 0 &&
              heap.allocAligned(64, 3) == 0, "heap rejects zero and non-power-of-two alignment");
        // Keep positive cases independent of allocator corruption on an old build.
        Heap validHeap(mem, 0x12000000, 0x13000000);
        bool valid = true;
        for (uint32_t alignment : {4u, 16u, 32u, 4096u, 65536u}) {
            for (uint32_t size : {0u, 1u, 2048u, 2049u, 8192u}) {
                const auto p = validHeap.allocAligned(size, alignment);
                valid &= p && !(p & (alignment - 1)) && validHeap.blockSize(p) >= size;
                if (p && size) { mem.write<uint8_t>(p, 0x5a); mem.write<uint8_t>(p + size - 1, 0xa5); }
                validHeap.free(p);
            }
        }
        check(valid && validHeap.stats().liveBlocks == 0 && validHeap.stats().badFrees == 0,
              "valid aligned allocations have writable capacity and can be freed");
    }

    {
        Memory::GuestArena mem;
        Heap heap(mem, 0x10000000, 0x11000000);
        const uint32_t a = heap.alloc(48), big = heap.alloc(512 * 1024);
        uint32_t start = 0, other = 0;
        const uint32_t one = heap.track(a + 20, 8, start), two = heap.track(big + 4096, 4, other);
        check(one && two && one != two && start == a && other == big && heap.track(a, 48, start) == one && heap.tracks(a, one), "heap: a block has one number for as long as it lives");
        check(!heap.track(a + 44, 8, start) && !heap.track(0x10ff0000, 4, start), "heap: none for what sticks out of a block, or is in none");
        check(heap.realloc(a, 40) == a && heap.tracks(a, one) && heap.realloc(a, 4000) != a && !heap.tracks(a, one), "heap: a block that moves isn't the same any more");
        // Nobody gives it back while someone works with it.
        std::atomic<bool> gone{false};
        bool early = true;
        std::thread giver;
        const bool did = heap.whileTracked(big, two, [&] {
            giver = std::thread([&] { heap.free(big); gone = true; });
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            early = gone;
        });
        giver.join();
        check(did && !early && gone && !heap.whileTracked(big, two, [] {}), "heap: a block stays while someone works with it");
        check(heap.alloc(512 * 1024) == big && !heap.tracks(big, two) && heap.track(big, 4, start) != two, "heap: nor is another one at the same address");
    }

    {
        Memory::GuestArena mem;
        Heap heap(mem, 0x10000000, 0x11000000);
        const auto before = heap.stats();

        for (int i = 0; i < 100; ++i) {
            uint32_t a = heap.alloc(100);
            uint32_t b = heap.allocZeroed(200);
            uint32_t c = heap.allocAligned(300, 4096);

            uint32_t a2 = heap.realloc(a, 150);
            uint32_t b2 = heap.realloc(b, 250);

            heap.free(a2);
            heap.free(b2);
            heap.free(c);
        }

        const auto after = heap.stats();
        check(before.liveBytes == after.liveBytes && before.liveBlocks == after.liveBlocks,
              "heap allocation/reallocation/deallocation symmetry leaves no leaked bytes");

        // POSIX: realloc failure leaves the original block allocated.
        uint32_t a = heap.alloc(100);
        const uint32_t oldSize = heap.blockSize(a);
        mem.write<uint8_t>(a, 0x5a);
        mem.write<uint8_t>(a + 99, 0xa5);
        const auto beforeFail = heap.stats();
        const uint32_t large = heap.realloc(a, 0x7FFFFFF0u);
        const auto afterFail = heap.stats();
        check(a != 0 && large == 0, "oversized realloc fails");
        check(oldSize >= 100 && heap.blockSize(a) == oldSize, "failed realloc preserves the original block size");
        check(mem.read<uint8_t>(a) == 0x5a && mem.read<uint8_t>(a + 99) == 0xa5,
              "failed realloc preserves the original bytes");
        check(beforeFail.liveBlocks == afterFail.liveBlocks && beforeFail.liveBytes == afterFail.liveBytes &&
              beforeFail.badFrees == afterFail.badFrees,
              "failed realloc does not change live heap stats");
        heap.free(a);
        check(heap.blockSize(a) == 0 && heap.stats().badFrees == beforeFail.badFrees,
              "the original block can still be freed after a failed realloc");
    }

    {
        // Small blocks are tracked by run class and a live bitmap, not per-block maps.
        Memory::GuestArena mem;
        Heap heap(mem, 0x10000000, 0x11000000);
        const uint32_t big = heap.alloc(5000);          // leaves top_ unaligned before the next run
        const uint32_t a = heap.alloc(40), b = heap.alloc(40), c = heap.alloc(2000);
        check(a && b && c && heap.blockSize(a) == 48 && heap.blockSize(c) == 2048 &&
              heap.blockSize(a + 16) == 0, "small blocks report their class size, interior pointers none");
        const auto bad = heap.stats().badFrees;
        heap.free(a + 16);
        heap.free(a);
        heap.free(a);
        check(heap.stats().badFrees == bad + 2 && heap.blockSize(a) == 0 && heap.blockSize(b) == 48,
              "interior and double frees of small blocks are rejected");
        check(heap.copyCStringWithinAllocation(b + 8, "1234567890123456789012345678901234567", 39) &&
                  !heap.copyCStringWithinAllocation(b + 8, "1234567890123456789012345678901234567890", 40) &&
                  !heap.copyCStringWithinAllocation(a + 8, "x", 1),
              "string bounds come from the small block containing the pointer");
        // A freed small block waits behind the next kReuseDelay (64) frees of its class before it is
        // handed out again, so a game that still touches a block just after freeing it keeps working.
        const uint32_t fresh = heap.alloc(33);
        check(fresh && fresh != a && heap.blockSize(fresh) == 48, "a just-freed small block is not handed out again at once");
        std::vector<uint32_t> churn;
        for (int i = 0; i < 64; ++i) churn.push_back(heap.alloc(40));
        for (uint32_t q : churn) heap.free(q);
        const uint32_t again = heap.alloc(33);
        check(again == a, "a freed small block is reused by its class once 64 later frees queue behind it");
        const uint32_t big2 = heap.alloc(3000);
        check(big2 && heap.blockSize(big2) == 3072 && heap.blockSize(big) == 5120,
              "big blocks share the space with aligned small runs");
        heap.free(again); heap.free(fresh); heap.free(b); heap.free(c); heap.free(big); heap.free(big2);
        check(heap.stats().liveBlocks == 0 && heap.stats().liveBytes == 0, "every block was released");
        // iOS's rounding: 16-byte steps to 496, 512-byte steps to 15 KB, then pages.
        check(heap.blockSize(heap.alloc(496)) == 496 && heap.blockSize(heap.alloc(497)) == 512 &&
                  heap.blockSize(heap.alloc(1852)) == 2048 && heap.blockSize(heap.alloc(15 * 1024)) == 15 * 1024 &&
                  heap.blockSize(heap.alloc(15 * 1024 + 1)) == 16 * 1024,
              "block sizes follow iOS's allocator (a 1852-byte object gets 2048 bytes)");
    }

    const auto home = std::filesystem::temp_directory_path() / ("hvm-heap-tests-" + std::to_string(getpid()));
    {
        ProcessConfig cfg;
        cfg.homePath = home.string();
        cfg.bundlePath = (home / "Test.app").string();
        Process p(cfg);
        auto& cpu = p.mainThread().cpu;
        p.mem().map(0xbee00000, 1u << 20, Memory::kProtRW);
        cpu.r[CPU::kSP] = 0xbef00000 - 256;
        const auto out = p.heap().allocZeroed(4);
        p.mainThread().errnoAddr = p.heap().allocZeroed(4);
        p.mem().write<uint32_t>(p.mainThread().errnoAddr, 77);
        auto call = [&](const char* name, std::initializer_list<uint32_t> args) {
            return uint32_t(p.callGuest(cpu, *p.lookupSymbol(name), args));
        };
        bool invalid = true;
        for (uint32_t alignment : {0u, 1u, 2u, 3u, 6u, 24u}) {
            p.mem().write<uint32_t>(out, 0x12345678);
            invalid &= call("_posix_memalign", {out, alignment, 64}) == 22 &&
                       p.mem().read<uint32_t>(out) == 0x12345678;
        }
        check(invalid && p.mem().read<uint32_t>(p.mainThread().errnoAddr) == 77,
              "posix_memalign returns guest EINVAL without changing output or errno");
        bool exhausted = call("_posix_memalign", {out, 4096, 0xfffffff0}) == 12 &&
                         p.mem().read<uint32_t>(out) == 0x12345678 &&
                         call("_valloc", {0xffffffff}) == 0 &&
                         call("_malloc_zone_memalign", {0, 4096, 0xfffffff0}) == 0;
        check(exhausted, "aligned libc entry points reject wrapped sizes and preserve failed output");
        const bool allocated = call("_posix_memalign", {out, 4, 31}) == 0;
        const auto block = p.mem().read<uint32_t>(out);
        check(allocated && block && !(block & 3) && p.heap().blockSize(block) >= 31,
              "posix_memalign uses the four-byte ARMv7 pointer alignment on a 64-bit host");
        if (allocated) call("_free", {block});
        p.heap().free(out);
        p.heap().free(p.mainThread().errnoAddr);
    }
    std::filesystem::remove_all(home);
    std::printf("heap tests: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
