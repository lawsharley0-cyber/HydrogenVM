// HydrogenVM — the desktop viewer's live picture (hvm run --frame-shm PATH).
//
// The engine maps PATH and rewrites it on every presented frame; tools/desktop.py maps the same
// file and shows the newest complete frame at the display's rate. No socket, no per-frame file
// churn: one memcpy per frame on the engine side.
//
// Layout, little-endian:
//    0  'HVF2'
//    4  sequence: odd while a frame is being written, even when the frame below is complete
//    8  width, 12 height (pixels)
//   16  scale (float: pixels per screen point)
//   20  capacity: pixel bytes the file holds (the file is 64 + capacity bytes)
//   24  interface orientation (UIInterfaceOrientation: 1 portrait, 2 upside down,
//       3 landscape right, 4 landscape left); the picture itself is always portrait
//   28..63 reserved, zero
//   64  RGBA pixels, premultiplied, row-major, width * 4 bytes per row
//
// A reader copies the header and pixels, then reads the sequence again: the frame is whole when
// both reads match and are even (a seqlock). The file only grows.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace Hydrogen {

class LiveFrame {
public:
    static constexpr uint32_t kMagic = 0x32465648;   // 'HVF2'
    static constexpr size_t kHeader = 64;

    LiveFrame() = default;
    LiveFrame(const LiveFrame&) = delete;
    LiveFrame& operator=(const LiveFrame&) = delete;
    ~LiveFrame() { close(); }

    bool open(const std::string& path) {
        close();
        fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd_ < 0) return false;
        return grow(0);
    }
    bool isOpen() const { return fd_ >= 0 && map_; }

    // Called from the engine's present callback (one thread at a time).
    void publish(const uint8_t* rgba, int width, int height, float scale, uint32_t orientation) {
        if (!isOpen() || width <= 0 || height <= 0 || width > 8192 || height > 8192) return;
        const size_t bytes = size_t(width) * size_t(height) * 4;
        if (bytes > capacity_ && !grow(bytes)) return;
        auto* seq = reinterpret_cast<uint32_t*>(map_ + 4);
        const uint32_t start = sequence_ + 1;   // odd: writing
        __atomic_store_n(seq, start, __ATOMIC_RELEASE);
        std::atomic_thread_fence(std::memory_order_release);
        const uint32_t w = uint32_t(width), h = uint32_t(height);
        std::memcpy(map_ + 8, &w, 4);
        std::memcpy(map_ + 12, &h, 4);
        std::memcpy(map_ + 16, &scale, 4);
        std::memcpy(map_ + 24, &orientation, 4);
        std::memcpy(map_ + kHeader, rgba, bytes);
        std::atomic_thread_fence(std::memory_order_release);
        sequence_ = start + 1;                  // even: complete
        __atomic_store_n(seq, sequence_, __ATOMIC_RELEASE);
    }

    void close() {
        if (map_) ::munmap(map_, kHeader + capacity_);
        if (fd_ >= 0) ::close(fd_);
        map_ = nullptr; fd_ = -1; capacity_ = 0;
    }

private:
    bool grow(size_t bytes) {
        const size_t want = bytes ? bytes : size_t(640) * 1136 * 4;
        if (map_) ::munmap(map_, kHeader + capacity_);
        map_ = nullptr;
        if (::ftruncate(fd_, off_t(kHeader + want)) != 0) { capacity_ = 0; return false; }
        void* m = ::mmap(nullptr, kHeader + want, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        if (m == MAP_FAILED) { capacity_ = 0; return false; }
        map_ = static_cast<uint8_t*>(m);
        capacity_ = want;
        const uint32_t magic = kMagic, cap = uint32_t(want);
        std::memcpy(map_, &magic, 4);
        __atomic_store_n(reinterpret_cast<uint32_t*>(map_ + 4), sequence_, __ATOMIC_RELEASE);
        std::memcpy(map_ + 20, &cap, 4);
        return true;
    }

    int fd_ = -1;
    uint8_t* map_ = nullptr;
    size_t capacity_ = 0;
    uint32_t sequence_ = 0;
};

} // namespace Hydrogen
