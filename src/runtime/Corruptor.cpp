// HydrogenVM — Corruption Mode (see Corruptor.hpp).
#include "runtime/Corruptor.hpp"
#include "runtime/Heap.hpp"
#include "runtime/Process.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Hydrogen::Runtime {

namespace {

// Decimals that a game counts places, speeds and sizes in. Pointers, counters and texts look different, and a game with a
// wrong pointer doesn't glitch: it ends.
bool isDecimal(uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    return std::isfinite(f) && std::fabs(f) >= 0.01f && std::fabs(f) <= 5000.0f;
}
float unit(uint32_t h) { return float(h & 0xFFFFFF) / float(0x1000000); }   // 0 ... 1
float between(uint32_t h, float low, float high) { return low + (high - low) * unit(h); }

constexpr size_t kMostHeard = 48, kMostHeardSamples = 4u << 20;

} // namespace

uint32_t Corruptor::mix(uint32_t a, uint32_t b) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du;
    h ^= h >> 12; h *= 0x297A2D39u;
    return h ^ h >> 15;
}

Corruptor::Corruptor(const CorruptionConfig& cfg) { configure(cfg); }

void Corruptor::configure(const CorruptionConfig& cfg) {
    std::lock_guard<std::mutex> turn(order_);
    CorruptionConfig c = cfg;
    if (!(c.intervalSeconds >= 0.2f)) c.intervalSeconds = 0.2f;
    c.maxCorruptions = std::max(0, c.maxCorruptions);
    c.strength = std::clamp(c.strength, 1, 3);
    if (!c.seed) c.seed = std::random_device{}() & 0xFFFFFF;   // six characters to pass on
    if (!c.seed) c.seed = 1;
    rng_.seed(c.seed);
    turn_ = 0;
    started_ = false;
    seed_ = c.seed;
    strength_ = c.strength;
    { std::lock_guard<std::mutex> lk(mu_); cfg_ = c; }
    enabled_.store(c.enabled, std::memory_order_relaxed);
}

CorruptionConfig Corruptor::config() const { std::lock_guard<std::mutex> lk(mu_); return cfg_; }
Corruptor::Glitches Corruptor::glitches() const { std::lock_guard<std::mutex> lk(mu_); return list_; }

std::string Corruptor::lastName() const {
    const auto all = glitches();
    if (all->empty()) return "";
    switch (all->back().kind) {
        case Kind::Model: return "Broken models";
        case Kind::Skin: return "Slipped textures";
        case Kind::Picture: return "Garbage pictures";
        case Kind::Limbs: return "Stretched limbs";
        case Kind::Colour: return "Wrong colors";
        case Kind::Sound: return "Wrong sounds";
        case Kind::Mix: return "Stuck sound";
        case Kind::Memory: return "Wrong numbers";
    }
    return "";
}

void Corruptor::publish(std::vector<Glitch> next) {
    uint32_t memory = 0, graphics = 0, audio = 0;
    for (const Glitch& g : next) ++(g.kind == Kind::Memory ? memory : g.kind == Kind::Sound || g.kind == Kind::Mix ? audio : graphics);
    const auto n = uint32_t(next.size());
    { std::lock_guard<std::mutex> lk(mu_); list_ = std::make_shared<const std::vector<Glitch>>(std::move(next)); }
    memoryCount_ = memory; graphicsCount_ = graphics; audioCount_ = audio; activeCount_ = n;
    version_.fetch_add(1, std::memory_order_acq_rel);
}

// ------------------------------------------------------------------ one after the other ---

void Corruptor::tick(Process& proc) {
    if (!enabled()) return;
    frame_.fetch_add(1, std::memory_order_relaxed);
    if (const uint8_t asked = asked_.exchange(0, std::memory_order_acq_rel)) {
        if (asked & uint8_t(Ask::Clear)) clear(proc);
        if (asked & uint8_t(Ask::Undo)) undo(proc);
        if (asked & uint8_t(Ask::Blast)) blastNow(proc);
    }
    std::lock_guard<std::mutex> turn(order_);
    if (memoryCount())
        for (const Glitch& g : *glitches())
            if (g.holds) proc.heap().whileTracked(g.block, g.number, [&] { proc.mem().write<uint32_t>(g.addr, g.corrupted); });
    const auto now = std::chrono::steady_clock::now();
    if (!started_) { last_ = now; started_ = true; return; }
    if (std::chrono::duration<float>(now - last_).count() < cfg_.intervalSeconds) return;
    last_ = now;
    if (cfg_.maxCorruptions == 0 || int(activeCount()) < cfg_.maxCorruptions) addOne(proc);
}

bool Corruptor::blastNow(Process& proc) {
    std::lock_guard<std::mutex> turn(order_);
    return (cfg_.maxCorruptions == 0 || int(activeCount()) < cfg_.maxCorruptions) && addOne(proc);
}

// The number goes back only into the very block it came from, and only where the game hasn't written one of its own since.
void Corruptor::takeBack(Process& proc, const Glitch& g) {
    if (g.kind != Kind::Memory) return;
    proc.heap().whileTracked(g.block, g.number, [&] {
        if (proc.mem().read<uint32_t>(g.addr) == g.corrupted) proc.mem().write<uint32_t>(g.addr, g.original);
    });
}

bool Corruptor::undo(Process& proc) {
    std::lock_guard<std::mutex> turn(order_);
    auto next = *glitches();
    if (next.empty()) return false;
    takeBack(proc, next.back());
    next.pop_back();
    publish(std::move(next));
    last_ = std::chrono::steady_clock::now();
    return true;
}

void Corruptor::clear(Process& proc) {
    std::lock_guard<std::mutex> turn(order_);
    const auto all = glitches();
    for (auto it = all->rbegin(); it != all->rend(); ++it) takeBack(proc, *it);
    publish({});
    started_ = false;
}

bool Corruptor::findMemory(Process& proc, Glitch& g) {
    const auto blocks = proc.heap().liveBlocks();
    if (blocks.empty()) return false;
    for (int attempt = 0; attempt < 400; ++attempt) {
        const auto [base, size] = blocks[rng_() % blocks.size()];
        if (size < 16 || size > (16u << 20)) continue;
        // Not the first words: an object's class and its count of owners. And one decimal among others.
        const uint32_t at = 8 + rng_() % ((size - 8) / 4) * 4;
        uint32_t start = 0;
        const uint32_t number = proc.heap().track(base + at, 4, start);
        if (!number || start != base) continue;
        uint32_t was = 0, neighbour = 0;
        if (!proc.heap().whileTracked(start, number, [&] {
                was = proc.mem().read<uint32_t>(base + at);
                neighbour = proc.mem().read<uint32_t>(at + 8 <= size ? base + at + 4 : base + at - 4);
            })) continue;
        if (!isDecimal(was) || (neighbour && !isDecimal(neighbour))) continue;
        float f;
        std::memcpy(&f, &was, 4);
        const uint32_t h = rng_();
        const float reach = float(cfg_.strength);
        // More or less of it, never of the other sign: a length below zero is where games end instead of glitching.
        f *= h & 1 ? between(h >> 4, 1.2f, 1.0f + reach) : between(h >> 4, 0.9f - 0.25f * reach, 0.9f);
        uint32_t now;
        std::memcpy(&now, &f, 4);
        bool done = false;
        proc.heap().whileTracked(start, number, [&] {
            if (proc.mem().read<uint32_t>(base + at) != was) return;
            proc.mem().write<uint32_t>(base + at, now);
            done = true;
        });
        if (!done) continue;
        g.addr = base + at; g.block = start; g.number = number;
        g.original = was; g.corrupted = now; g.holds = h >> 30 == 0;
        return true;
    }
    return false;
}

bool Corruptor::addOne(Process& proc) {
    // What the videos show most comes most often; the first few are all of another kind.
    static constexpr Kind kTurns[] = {Kind::Model, Kind::Picture, Kind::Sound, Kind::Memory, Kind::Limbs, Kind::Model, Kind::Skin,
                                      Kind::Mix, Kind::Picture, Kind::Memory, Kind::Colour, Kind::Model, Kind::Sound, Kind::Picture};
    Glitch g;
    bool found = false;
    for (size_t i = 0; i < std::size(kTurns) && !found; ++i) {
        g = {};
        g.kind = kTurns[turn_++ % std::size(kTurns)];
        // A number each time, also for one that is left out: with other switches the same code still gives the same rest.
        g.seed = mix(cfg_.seed, turn_);
        const bool sound = g.kind == Kind::Sound || g.kind == Kind::Mix;
        found = g.kind == Kind::Memory ? cfg_.affectMemory && findMemory(proc, g) : sound ? cfg_.affectAudio : cfg_.affectGraphics;
    }
    if (!found) return false;
    auto next = *glitches();
    next.push_back(g);
    publish(std::move(next));
    last_ = std::chrono::steady_clock::now();
    proc.logf(LogLevel::Info, "Corruption: glitch %u, %s", activeCount(), lastName().c_str());
    return true;
}

// ------------------------------------------------------------------ what is drawn ---

// Matrices: one alone places a thing, several are the bones of a figure.
void Corruptor::filterMatrix4(uint32_t key, float* m, int index, int count) const {
    if (!hasGraphics() || !m) return;
    if (count == 1 && m[15] == 0 && std::fabs(m[11]) == 1.0f && m[1] == 0 && m[4] == 0) return;   // the camera's lens
    const float reach = float(strength());
    for (const Glitch& g : *glitches()) {
        if (g.kind != Kind::Limbs) continue;
        const uint32_t h = mix(g.seed, count > 1 ? 0x1000u + uint32_t(index) : key);
        if (h % 100 >= uint32_t(count > 1 ? 8 * reach : 9 * reach)) continue;
        const int axis = int(h >> 8) % 3;
        const float by = count > 1 ? between(h >> 10, -0.6f, 1.2f) * reach : between(h >> 10, -0.12f, 0.25f) * reach;
        if ((h >> 7 & 1) || count == 1) for (int i = 0; i < 4; ++i) m[axis * 4 + i] *= 1.0f + by;   // stretched along one side
        else for (int i = 0; i < 3; ++i) m[axis * 4 + i] += by * m[((axis + 1) % 3) * 4 + i];       // twisted
    }
}

void Corruptor::filterVec4(uint32_t key, float* v, int index, int count) const {
    if (!hasGraphics() || !v) return;
    const float reach = float(strength());
    for (const Glitch& g : *glitches()) {
        if (g.kind == Kind::Limbs && count >= 6) {   // three of them are one bone
            const uint32_t h = mix(g.seed, 0x1000u + uint32_t(index / 3));
            if (h % 100 < uint32_t(8 * reach)) v[(h >> 8) % 3] *= 1.0f + between(h >> 10, -0.6f, 1.2f) * reach;
        } else if (g.kind == Kind::Colour && count == 1 && v[3] == 1.0f && std::min({v[0], v[1], v[2]}) >= 0 && std::max({v[0], v[1], v[2]}) <= 1) {
            filterColor4(v[0], v[1], v[2], v[3], key);
            return;
        }
    }
}

void Corruptor::filterColor4(float& r, float& g, float& b, float&, uint32_t key) const {
    if (!hasGraphics()) return;
    float* c[3] = {&r, &g, &b};
    for (const Glitch& one : *glitches()) {
        if (one.kind != Kind::Colour) continue;
        const uint32_t h = mix(one.seed, key);
        if (h % 100 >= uint32_t(20 * strength())) continue;
        std::swap(*c[(h >> 8) % 3], *c[(h >> 10) % 3]);
        float& x = *c[(h >> 12) % 3];
        x = std::clamp(h >> 14 & 1 ? 1.0f - x : x * between(h >> 15, 0.2f, 1.8f), 0.0f, 1.0f);
    }
}

void Corruptor::filterScale3(float& x, float& y, float& z) const {
    if (!hasGraphics()) return;
    float* c[3] = {&x, &y, &z};
    for (const Glitch& g : *glitches())
        if (g.kind == Kind::Limbs) *c[(g.seed >> 8) % 3] *= between(g.seed >> 10, 0.8f, 1.0f + 0.2f * float(strength()));
}

// ------------------------------------------------------------------ what is heard ---

namespace {
// The same few moments again and again, as a sound chip that isn't told what comes next.
void stick(std::vector<int16_t>& s, size_t from, size_t to, size_t frames) {
    for (size_t i = from + frames; i < to; ++i) { s[i * 2] = s[(i - frames) * 2]; s[i * 2 + 1] = s[(i - frames) * 2 + 1]; }
}
} // namespace

Corruptor::Pcm Corruptor::filterSound(Pcm pcm, int& rate, float& pitch) {
    if (!enabled() || !pcm || pcm->size() < 64 || pcm->size() % 2) return pcm;
    std::lock_guard<std::mutex> lk(soundMu_);
    // Which one it is. A game may load it anew, so it goes by what is in it.
    uint32_t key = uint32_t(pcm->size());
    for (size_t i = 0; i < pcm->size(); i += pcm->size() / 32) key = mix(key, uint16_t((*pcm)[i]));
    if (heard_.size() < kMostHeard && heardSamples_ + pcm->size() <= kMostHeardSamples &&
        std::none_of(heard_.begin(), heard_.end(), [&](const Heard& h) { return h.pcm == pcm || *h.pcm == *pcm; })) {
        heard_.push_back({pcm, rate});
        heardSamples_ += pcm->size();
    }
    if (!hasAudio()) return pcm;
    const float reach = float(strength());
    for (const Glitch& g : *glitches()) {
        if (g.kind != Kind::Sound) continue;
        const uint32_t h = mix(g.seed, key);
        if (h % 100 >= uint32_t(25 * reach)) continue;
        const size_t frames = pcm->size() / 2;
        switch (h >> 8 & 3) {
            case 0: {   // the wrong one
                const Heard& other = heard_[(h >> 12) % heard_.size()];
                pcm = other.pcm; rate = other.rate;
                break;
            }
            case 1: {   // stuck soon after it began
                auto own = std::make_shared<std::vector<int16_t>>(*pcm);
                const size_t piece = std::clamp<size_t>(size_t(between(h >> 12, 0.02f, 0.16f) * float(rate)), 16, frames);
                stick(*own, std::min(size_t(unit(h >> 6) * 0.4f * float(frames)), frames - piece), frames, piece);
                pcm = std::move(own);
                break;
            }
            case 2: pitch *= std::exp2(between(h >> 12, -0.6f, 0.6f) * reach); break;
            default: {   // its pieces in another order
                auto own = std::make_shared<std::vector<int16_t>>(*pcm);
                const size_t piece = std::max<size_t>(frames / 12, 256);
                for (size_t i = 0; (i + 1) * piece <= frames; ++i) {
                    const size_t from = mix(h, uint32_t(i)) % (frames - piece + 1);
                    std::copy_n(pcm->begin() + long(from * 2), piece * 2, own->begin() + long(i * piece * 2));
                }
                pcm = std::move(own);
            }
        }
    }
    return pcm;
}

Corruptor::Pcm Corruptor::filterStream(Pcm pcm) const {
    if (!hasAudio() || !pcm || pcm->size() < 1024 || pcm->size() % 2) return pcm;
    const uint32_t moment = frame() / 45;
    for (const Glitch& g : *glitches()) {
        if (g.kind != Kind::Sound) continue;
        const uint32_t h = mix(g.seed, moment);
        if (h % 100 >= uint32_t(6 * strength())) continue;
        auto own = std::make_shared<std::vector<int16_t>>(*pcm);
        stick(*own, 0, own->size() / 2, 64 + (h >> 8) % (own->size() / 4));
        return own;
    }
    return pcm;
}

void Corruptor::filterAudio(float* left, float* right, size_t frames) {
    if (!hasAudio() || !left || !right || !frames) return;
    constexpr size_t kKeep = 44100 / 4;
    for (const Glitch& g : *glitches()) {
        if (g.kind != Kind::Mix) continue;
        if (g.seed % 3 == 0) {   // too few steps of loudness and time
            const float levels = between(g.seed >> 8, 10.0f, 40.0f) / float(strength());
            const size_t hold = 2 + (g.seed >> 16) % size_t(2 * strength());
            for (size_t i = 0; i < frames; ++i) {
                const size_t from = i - i % hold;
                left[i] = std::round(left[from] * levels) / levels;
                right[i] = std::round(right[from] * levels) / levels;
            }
            continue;
        }
        // Now and then all of it hangs for a moment.
        if (!stuckLeft_ && stuckL_.size() == kKeep && mix(g.seed, uint32_t(played_ / 22050)) % 100 < uint32_t(5 * strength()))
            stuckLeft_ = size_t(between(mix(g.seed, uint32_t(played_)), 0.15f, 0.5f * float(strength())) * 44100.0f);
    }
    stuckL_.resize(kKeep); stuckR_.resize(kKeep);
    const size_t piece = 1500 + seed() % 6000;
    for (size_t i = 0; i < frames; ++i) {
        if (stuckLeft_) {   // the last piece again and again
            --stuckLeft_;
            const size_t from = (stuckAt_ + kKeep - piece) % kKeep;
            left[i] = stuckL_[from]; right[i] = stuckR_[from];
        }
        stuckL_[stuckAt_] = left[i]; stuckR_[stuckAt_] = right[i];
        stuckAt_ = (stuckAt_ + 1) % kKeep;
        left[i] = std::clamp(std::tanh(left[i]), -0.95f, 0.95f);   // however it sounds, it doesn't hurt
        right[i] = std::clamp(std::tanh(right[i]), -0.95f, 0.95f);
    }
    played_ += frames;
}

} // namespace Hydrogen::Runtime
