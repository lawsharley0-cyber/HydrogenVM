// HydrogenVM — Progressive Real-Time Corruption Mode (RTC / Wii-style).
//
// Starts clean at t = 0 and adds a new BlastUnit every `intervalSeconds` up to `maxCorruptions`
// (0 = unlimited), stacking distortions across guest memory (physics/positions/values), graphics
// (texture swaps, matrix/vertex/color warps), and audio (stutter loops, bitcrush, pitch/ring-mod,
// always soft-limited). Off by default with a single atomic check on hot paths.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <random>
#include <unordered_map>
#include <vector>

namespace Hydrogen::Runtime {

class Process;

struct CorruptionConfig {
    bool enabled = false;
    float intervalSeconds = 5.0f;   // seconds between each newly added corruption (clamped >= 0.2f)
    int maxCorruptions = 0;         // 0 = unlimited; > 0 = cap total stacked corruptions
    uint32_t seed = 0;              // 0 = random seed per session
    bool affectMemory = true;       // guest heap float/int mutations + freeze units
    bool affectGraphics = true;     // texture swaps, matrix/uniform/color/transform warps
    bool affectAudio = true;        // DSP stutter/loop, bitcrush, ring-mod, channel flips (soft-limited)
};

class Corruptor {
public:
    explicit Corruptor(const CorruptionConfig& cfg = {});

    void configure(const CorruptionConfig& cfg);
    CorruptionConfig config() const;

    bool enabled() const { return enabled_.load(std::memory_order_relaxed); }
    bool hasGraphics() const { return graphicsCount_.load(std::memory_order_relaxed) > 0; }
    bool hasAudio() const { return audioCount_.load(std::memory_order_relaxed) > 0; }
    uint32_t activeCount() const { return activeCount_.load(std::memory_order_relaxed); }
    uint32_t graphicsCount() const { return graphicsCount_.load(std::memory_order_relaxed); }
    uint32_t audioCount() const { return audioCount_.load(std::memory_order_relaxed); }
    uint32_t memoryCount() const { return memoryCount_.load(std::memory_order_relaxed); }

    // Called from the frame loop; adds a new corruption when `intervalSeconds` has elapsed
    // and re-applies any active freeze memory units.
    void tick(Process& proc);
    // Immediately adds one corruption unit (ignores timer; respects maxCorruptions if > 0).
    bool blastNow(Process& proc);
    // Restores original guest memory bytes and clears all active BlastUnits.
    void clear(Process& proc);

    // Graphics hooks (fast-pathed behind `hasGraphics()`).
    uint32_t filterTexture(uint32_t texId);
    void filterMatrix4(int32_t location, float* m16);
    void filterVec4(int32_t location, float* v4);
    void filterColor4(float& r, float& g, float& b, float& a);
    void filterScale3(float& x, float& y, float& z);

    // Audio hook (fast-pathed behind `hasAudio()`, always soft-limited to [-0.95, 0.95]).
    void filterAudio(float* left, float* right, size_t frames);

private:
    enum class Domain { Memory, TextureSwap, MatrixWarp, ColorWarp, Audio };

    struct MemoryBlast {
        uint32_t addr = 0;
        uint32_t original = 0;
        uint32_t corrupted = 0;
        bool freeze = false;
    };
    struct MatrixBlast {
        int32_t slot = 0;      // matches location % 16 (or -1 for all)
        int index = 0;         // 0..15 in 4x4 matrix
        float delta = 0.0f;
        float scale = 1.0f;
        float freq = 0.0f;     // animated wobble frequency
    };
    struct ColorBlast {
        int channel = 0;       // 0=R, 1=G, 2=B, 3=A
        float bias = 0.0f;
        float mult = 1.0f;
    };
    struct AudioBlast {
        enum class Kind { Stutter, Bitcrush, RingMod, ChannelSwap, SampleHold } kind = Kind::Bitcrush;
        float amount = 0.0f;
        float freq = 0.0f;
        size_t period = 64;
    };

    bool addOneLocked(Process& proc);
    bool addMemoryBlastLocked(Process& proc);

    mutable std::mutex mu_;
    CorruptionConfig cfg_;
    std::mt19937 rng_;
    std::chrono::steady_clock::time_point lastBlast_{};
    bool timerStarted_ = false;
    uint32_t nextDomainIndex_ = 0;
    uint64_t audioSampleCursor_ = 0;
    uint64_t frameTick_ = 0;

    std::atomic<bool> enabled_{false};
    std::atomic<uint32_t> activeCount_{0};
    std::atomic<uint32_t> memoryCount_{0};
    std::atomic<uint32_t> graphicsCount_{0};
    std::atomic<uint32_t> audioCount_{0};

    std::vector<MemoryBlast> memoryBlasts_;
    std::vector<uint32_t> seenTextures_;
    std::unordered_map<uint32_t, uint32_t> textureSwaps_;
    std::vector<MatrixBlast> matrixBlasts_;
    std::vector<ColorBlast> colorBlasts_;
    std::vector<AudioBlast> audioBlasts_;
    std::vector<float> stutterBufL_;
    std::vector<float> stutterBufR_;
};

} // namespace Hydrogen::Runtime
