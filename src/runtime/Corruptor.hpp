// HydrogenVM — Corruption Mode: what the Wii corruption videos do to a game, live while it runs.
//
// It starts clean. Every `intervalSeconds` one more glitch is added on top of the others: models whose corners fly off,
// pictures that turn to garbage or trade places, limbs that stretch, wrong and stuck sounds, numbers in memory that are off.
// A glitch is a kind and a seed. What it hits follows from the two, so a broken model stays broken the same way from picture
// to picture, and the same code gives a friend the same glitches in the same order. Off by default; the hot paths ask one
// atomic then. What is drawn is changed on its way to the chip (gl/Glitch.cpp), never the game's own copy.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <vector>

namespace Hydrogen::Runtime {

class Process;

struct CorruptionConfig {
    bool enabled = false;
    float intervalSeconds = 5.0f;   // between two glitches (at least 0.2)
    int maxCorruptions = 0;         // 0: no end
    uint32_t seed = 0;              // the code; 0: a new one each time
    int strength = 2;               // 1 a little, 2 wild, 3 total chaos
    bool affectMemory = true;       // decimals in the game's memory: places, speeds, sizes
    bool affectGraphics = true;     // models, pictures, limbs, colours
    bool affectAudio = true;        // wrong, stuck, slow and torn sounds
};

class Corruptor {
public:
    enum class Kind : uint8_t { Model, Skin, Picture, Limbs, Colour, Sound, Mix, Memory };
    struct Glitch {
        Kind kind = Kind::Model;
        uint32_t seed = 0;
        // Memory: a word in a block of the game's heap that is still the same one (Heap::track).
        uint32_t addr = 0, block = 0, number = 0, original = 0, corrupted = 0;
        bool holds = false;   // written again with each picture
    };
    using Glitches = std::shared_ptr<const std::vector<Glitch>>;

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
    // Goes up with every change of the list.
    uint32_t version() const { return version_.load(std::memory_order_acquire); }
    uint32_t frame() const { return frame_.load(std::memory_order_relaxed); }
    uint32_t seed() const { return seed_.load(std::memory_order_relaxed); }   // the code of this game's glitches
    int strength() const { return strength_.load(std::memory_order_relaxed); }
    Glitches glitches() const;
    std::string lastName() const;   // the newest one, in words ("" without any)

    // With each picture, on the game's thread: does what was asked for, adds the next glitch when its time has come, and
    // keeps the numbers that are held.
    void tick(Process& proc);
    bool blastNow(Process& proc);   // one more now; false at the limit
    bool undo(Process& proc);       // takes the newest one back
    void clear(Process& proc);      // takes all of them back
    // The player's buttons, from any thread. Done with the next picture, by tick().
    enum class Ask : uint8_t { Blast = 1, Undo = 2, Clear = 4 };
    void ask(Ask what) { asked_.fetch_or(uint8_t(what), std::memory_order_acq_rel); }

    // `key` names the thing that is drawn (its picture), so the same thing is hit each time.
    void filterMatrix4(uint32_t key, float* m16, int index = 0, int count = 1) const;
    void filterVec4(uint32_t key, float* v4, int index = 0, int count = 1) const;
    void filterColor4(float& r, float& g, float& b, float& a, uint32_t key = 0) const;
    void filterScale3(float& x, float& y, float& z) const;

    // A sound that starts: another one, a stuck or torn one, or itself. `pitch` is multiplied.
    using Pcm = std::shared_ptr<const std::vector<int16_t>>;   // interleaved stereo
    Pcm filterSound(Pcm pcm, int& rate, float& pitch);
    // Of a stream, one buffer: as long as it was.
    Pcm filterStream(Pcm pcm) const;
    // The finished mix. Never louder than 0.95.
    void filterAudio(float* left, float* right, size_t frames);

    static uint32_t mix(uint32_t a, uint32_t b);   // a number that looks random, always the same for the same two

private:
    bool addOne(Process& proc);
    bool findMemory(Process& proc, Glitch& g);
    void takeBack(Process& proc, const Glitch& g);
    void publish(std::vector<Glitch> next);

    std::mutex order_;            // tick, blast, undo and clear one after the other; taken before mu_
    mutable std::mutex mu_;
    CorruptionConfig cfg_;        // mu_
    Glitches list_ = std::make_shared<const std::vector<Glitch>>();   // mu_
    std::mt19937 rng_;            // order_
    std::chrono::steady_clock::time_point last_{};   // order_
    bool started_ = false;        // order_
    uint32_t turn_ = 0;           // order_

    std::atomic<bool> enabled_{false};
    std::atomic<uint8_t> asked_{0};
    std::atomic<int> strength_{2};
    std::atomic<uint32_t> activeCount_{0}, memoryCount_{0}, graphicsCount_{0}, audioCount_{0}, version_{0}, frame_{0}, seed_{0};

    std::mutex soundMu_;
    struct Heard { Pcm pcm; int rate; };
    std::vector<Heard> heard_;    // short sounds of this game, to take the wrong one from; soundMu_
    size_t heardSamples_ = 0;
    std::vector<float> stuckL_, stuckR_;   // the audio thread's alone, as the two below
    size_t stuckAt_ = 0, stuckLeft_ = 0;
    uint64_t played_ = 0;
};

} // namespace Hydrogen::Runtime
