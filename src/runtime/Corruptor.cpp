// HydrogenVM — Progressive Real-Time Corruption Mode implementation.
#include "runtime/Corruptor.hpp"
#include "runtime/Heap.hpp"
#include "runtime/Process.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Hydrogen::Runtime {

namespace {

bool looksLikeSafeFloat(uint32_t bits) {
    const uint32_t exp = (bits >> 23) & 0xFFu;
    if (exp < 115 || exp > 142) return false; // roughly [2^-12, 2^15], skips pointers/ints/NaN/Inf
    float f = 0.0f;
    std::memcpy(&f, &bits, 4);
    return std::isfinite(f) && std::fabs(f) >= 0.001f && std::fabs(f) <= 20000.0f;
}

bool looksLikePointer(uint32_t bits) {
    // Guest code/heap/stack addresses live in [0x00100000, 0xFFFF0000); skip anything resembling a pointer.
    return bits >= 0x00100000u && bits < 0xFFFF0000u;
}

} // namespace

Corruptor::Corruptor(const CorruptionConfig& cfg) {
    configure(cfg);
}

void Corruptor::configure(const CorruptionConfig& cfg) {
    std::lock_guard<std::mutex> lk(mu_);
    cfg_ = cfg;
    if (cfg_.intervalSeconds < 0.2f) cfg_.intervalSeconds = 0.2f;
    if (cfg_.maxCorruptions < 0) cfg_.maxCorruptions = 0;
    const uint32_t s = cfg_.seed ? cfg_.seed
                                 : uint32_t(std::chrono::steady_clock::now().time_since_epoch().count());
    rng_.seed(s);
    enabled_.store(cfg_.enabled, std::memory_order_relaxed);
    timerStarted_ = false;
}

CorruptionConfig Corruptor::config() const {
    std::lock_guard<std::mutex> lk(mu_);
    return cfg_;
}

void Corruptor::tick(Process& proc) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> lk(mu_);
    ++frameTick_;
    // Re-apply active freeze memory blasts (RTC Hellgenie / Freeze engine).
    for (const auto& mb : memoryBlasts_) {
        if (!mb.freeze) continue;
        if (proc.mem().isMapped(mb.addr))
            proc.mem().write<uint32_t>(mb.addr, mb.corrupted);
    }
    const auto now = std::chrono::steady_clock::now();
    if (!timerStarted_) {
        lastBlast_ = now;
        timerStarted_ = true;
        return;
    }
    const float elapsed = std::chrono::duration<float>(now - lastBlast_).count();
    if (elapsed >= cfg_.intervalSeconds) {
        if (cfg_.maxCorruptions == 0 || int(activeCount_.load(std::memory_order_relaxed)) < cfg_.maxCorruptions) {
            if (addOneLocked(proc)) {
                lastBlast_ = now;
            }
        }
    }
}

bool Corruptor::blastNow(Process& proc) {
    std::lock_guard<std::mutex> lk(mu_);
    if (cfg_.maxCorruptions > 0 && int(activeCount_.load(std::memory_order_relaxed)) >= cfg_.maxCorruptions)
        return false;
    return addOneLocked(proc);
}

void Corruptor::clear(Process& proc) {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = memoryBlasts_.rbegin(); it != memoryBlasts_.rend(); ++it) {
        if (proc.mem().isMapped(it->addr))
            proc.mem().write<uint32_t>(it->addr, it->original);
    }
    memoryBlasts_.clear();
    textureSwaps_.clear();
    matrixBlasts_.clear();
    colorBlasts_.clear();
    audioBlasts_.clear();
    stutterBufL_.clear();
    stutterBufR_.clear();
    activeCount_.store(0, std::memory_order_relaxed);
    memoryCount_.store(0, std::memory_order_relaxed);
    graphicsCount_.store(0, std::memory_order_relaxed);
    audioCount_.store(0, std::memory_order_relaxed);
    timerStarted_ = false;
}

bool Corruptor::addMemoryBlastLocked(Process& proc) {
    // Scan live writable guest heap allocations and pick a safe float or small integer word
    // (avoiding pointers & headers so the game mutates physics/transforms/values rather than crashing).
    const auto regions = proc.heap().liveBlocks();
    if (regions.empty()) return false;
    std::uniform_int_distribution<size_t> pickBlock(0, regions.size() - 1);
    for (int attempt = 0; attempt < 48; ++attempt) {
        const auto [base, size] = regions[pickBlock(rng_)];
        if (size < 16 || size > (16u << 20)) continue;
        // Skip first 8 bytes (object isa/vtable/refcount header).
        const uint32_t words = (size - 8) / 4;
        if (words == 0) continue;
        std::uniform_int_distribution<uint32_t> pickWord(0, words - 1);
        const uint32_t addr = base + 8 + pickWord(rng_) * 4;
        if (!proc.mem().isMapped(addr)) continue;
        const uint32_t orig = proc.mem().read<uint32_t>(addr);
        if (orig == 0 || orig == 0xFFFFFFFFu) continue;
        uint32_t mutated = orig;
        if (looksLikeSafeFloat(orig)) {
            float f = 0.0f;
            std::memcpy(&f, &orig, 4);
            std::uniform_int_distribution<int> mode(0, 3);
            switch (mode(rng_)) {
                case 0: f *= std::uniform_real_distribution<float>(0.35f, 2.4f)(rng_); break;
                case 1: f = -f; break;
                case 2: f += std::uniform_real_distribution<float>(-12.0f, 12.0f)(rng_); break;
                case 3: f *= std::uniform_real_distribution<float>(-1.8f, 1.8f)(rng_); break;
            }
            if (!std::isfinite(f)) continue;
            std::memcpy(&mutated, &f, 4);
        } else if (!looksLikePointer(orig) && orig < 65536u) {
            std::uniform_int_distribution<int> delta(-32, 32);
            const int32_t v = std::max<int32_t>(0, int32_t(orig) + delta(rng_));
            mutated = uint32_t(v);
        } else {
            continue;
        }
        if (mutated == orig) continue;
        proc.mem().write<uint32_t>(addr, mutated);
        const bool freeze = (rng_() % 3u) == 0u;
        memoryBlasts_.push_back({addr, orig, mutated, freeze});
        memoryCount_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    return false;
}

bool Corruptor::addOneLocked(Process& proc) {
    std::vector<Domain> pool;
    if (cfg_.affectGraphics) {
        pool.push_back(Domain::MatrixWarp);
        pool.push_back(Domain::ColorWarp);
        if (seenTextures_.size() >= 2) pool.push_back(Domain::TextureSwap);
    }
    if (cfg_.affectMemory) pool.push_back(Domain::Memory);
    if (cfg_.affectAudio) pool.push_back(Domain::Audio);
    if (pool.empty()) return false;

    const Domain chosen = pool[nextDomainIndex_++ % pool.size()];
    bool added = false;
    switch (chosen) {
        case Domain::Memory:
            added = addMemoryBlastLocked(proc);
            if (!added && cfg_.affectGraphics) {
                // Fall back to a graphics warp if heap has no safe float/int candidate yet.
                MatrixBlast mb;
                mb.slot = int32_t(rng_() % 8u);
                mb.index = int(rng_() % 16u);
                mb.scale = std::uniform_real_distribution<float>(0.75f, 1.35f)(rng_);
                mb.delta = std::uniform_real_distribution<float>(-0.18f, 0.18f)(rng_);
                mb.freq = std::uniform_real_distribution<float>(0.02f, 0.15f)(rng_);
                matrixBlasts_.push_back(mb);
                graphicsCount_.fetch_add(1, std::memory_order_relaxed);
                added = true;
            }
            break;
        case Domain::TextureSwap:
            if (seenTextures_.size() >= 2) {
                std::uniform_int_distribution<size_t> pick(0, seenTextures_.size() - 1);
                const uint32_t a = seenTextures_[pick(rng_)];
                uint32_t b = seenTextures_[pick(rng_)];
                if (b == a) b = seenTextures_[(pick(rng_) + 1) % seenTextures_.size()];
                textureSwaps_[a] = b;
                graphicsCount_.fetch_add(1, std::memory_order_relaxed);
                added = true;
            }
            break;
        case Domain::MatrixWarp: {
            MatrixBlast mb;
            mb.slot = int32_t(rng_() % 8u);
            mb.index = int(rng_() % 16u);
            mb.scale = std::uniform_real_distribution<float>(0.7f, 1.4f)(rng_);
            mb.delta = std::uniform_real_distribution<float>(-0.22f, 0.22f)(rng_);
            mb.freq = std::uniform_real_distribution<float>(0.02f, 0.18f)(rng_);
            matrixBlasts_.push_back(mb);
            graphicsCount_.fetch_add(1, std::memory_order_relaxed);
            added = true;
            break;
        }
        case Domain::ColorWarp: {
            ColorBlast cb;
            cb.channel = int(rng_() % 3u); // R, G, or B (keep alpha mostly visible)
            cb.mult = std::uniform_real_distribution<float>(0.4f, 1.6f)(rng_);
            cb.bias = std::uniform_real_distribution<float>(-0.25f, 0.25f)(rng_);
            colorBlasts_.push_back(cb);
            graphicsCount_.fetch_add(1, std::memory_order_relaxed);
            added = true;
            break;
        }
        case Domain::Audio: {
            AudioBlast ab;
            const uint32_t k = rng_() % 5u;
            ab.kind = k == 0 ? AudioBlast::Kind::Bitcrush
                    : k == 1 ? AudioBlast::Kind::RingMod
                    : k == 2 ? AudioBlast::Kind::SampleHold
                    : k == 3 ? AudioBlast::Kind::Stutter
                             : AudioBlast::Kind::ChannelSwap;
            ab.amount = std::uniform_real_distribution<float>(0.15f, 0.55f)(rng_);
            ab.freq = std::uniform_real_distribution<float>(12.0f, 380.0f)(rng_);
            ab.period = size_t(std::uniform_int_distribution<int>(8, 120)(rng_));
            audioBlasts_.push_back(ab);
            audioCount_.fetch_add(1, std::memory_order_relaxed);
            added = true;
            break;
        }
    }
    if (added) {
        const uint32_t total = activeCount_.fetch_add(1, std::memory_order_relaxed) + 1;
        proc.logf(LogLevel::Info, "[Corruptor] Blast #%u (mem=%u, gfx=%u, aud=%u)",
                  total, memoryCount(), graphicsCount(), audioCount());
    }
    return added;
}

uint32_t Corruptor::filterTexture(uint32_t texId) {
    if (!enabled() || texId == 0) return texId;
    std::lock_guard<std::mutex> lk(mu_);
    if (seenTextures_.size() < 256 &&
        std::find(seenTextures_.begin(), seenTextures_.end(), texId) == seenTextures_.end()) {
        seenTextures_.push_back(texId);
    }
    if (auto it = textureSwaps_.find(texId); it != textureSwaps_.end()) return it->second;
    return texId;
}

void Corruptor::filterMatrix4(int32_t location, float* m16) {
    if (!hasGraphics() || !m16) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (matrixBlasts_.empty()) return;
    const int32_t slot = (location >= 0 ? location : 0) % 8;
    const float t = float(frameTick_) * 0.05f;
    for (const auto& mb : matrixBlasts_) {
        if (mb.slot != slot && matrixBlasts_.size() < 8) continue;
        const float wob = std::sin(t * mb.freq + float(mb.index));
        m16[mb.index] = m16[mb.index] * mb.scale + mb.delta * wob;
    }
}

void Corruptor::filterVec4(int32_t location, float* v4) {
    if (!hasGraphics() || !v4) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (colorBlasts_.empty()) return;
    const size_t n = std::min<size_t>(colorBlasts_.size(), 4);
    for (size_t i = 0; i < n; ++i) {
        const auto& cb = colorBlasts_[(size_t(std::max(0, location)) + i) % colorBlasts_.size()];
        v4[cb.channel] = v4[cb.channel] * cb.mult + cb.bias;
    }
}

void Corruptor::filterColor4(float& r, float& g, float& b, float& a) {
    if (!hasGraphics()) return;
    std::lock_guard<std::mutex> lk(mu_);
    float c[4] = {r, g, b, a};
    for (const auto& cb : colorBlasts_) {
        c[cb.channel] = std::clamp(c[cb.channel] * cb.mult + cb.bias, 0.0f, 1.0f);
    }
    r = c[0]; g = c[1]; b = c[2]; a = c[3];
}

void Corruptor::filterScale3(float& x, float& y, float& z) {
    if (!hasGraphics()) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (matrixBlasts_.empty()) return;
    const float t = float(frameTick_) * 0.05f;
    const auto& mb = matrixBlasts_.back();
    const float s = 1.0f + mb.delta * std::sin(t * mb.freq);
    x *= s;
    y /= std::max(0.25f, s);
    z *= (1.0f + 0.5f * mb.delta);
}

void Corruptor::filterAudio(float* left, float* right, size_t frames) {
    if (!hasAudio() || !left || !right || frames == 0) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (audioBlasts_.empty()) return;
    constexpr float kTwoPi = 6.28318530718f;
    constexpr float kRate = 44100.0f;
    for (const auto& ab : audioBlasts_) {
        switch (ab.kind) {
            case AudioBlast::Kind::Bitcrush: {
                const float levels = std::max(4.0f, 64.0f * (1.0f - ab.amount));
                for (size_t i = 0; i < frames; ++i) {
                    left[i] = std::round(left[i] * levels) / levels;
                    right[i] = std::round(right[i] * levels) / levels;
                }
                break;
            }
            case AudioBlast::Kind::RingMod: {
                for (size_t i = 0; i < frames; ++i) {
                    const float ph = kTwoPi * ab.freq * float(audioSampleCursor_ + i) / kRate;
                    const float mod = (1.0f - ab.amount) + ab.amount * std::sin(ph);
                    left[i] *= mod;
                    right[i] *= mod;
                }
                break;
            }
            case AudioBlast::Kind::SampleHold: {
                const size_t step = std::max<size_t>(2, ab.period / 4);
                float hl = left[0], hr = right[0];
                for (size_t i = 0; i < frames; ++i) {
                    if ((i % step) == 0) { hl = left[i]; hr = right[i]; }
                    left[i] = hl;
                    right[i] = hr;
                }
                break;
            }
            case AudioBlast::Kind::Stutter: {
                const size_t win = std::min<size_t>(frames, std::max<size_t>(128, ab.period * 4));
                if (stutterBufL_.size() < win) {
                    stutterBufL_.assign(left, left + win);
                    stutterBufR_.assign(right, right + win);
                } else if (((audioSampleCursor_ / 4096) & 3u) == 0u) {
                    for (size_t i = 0; i < frames; ++i) {
                        left[i] = stutterBufL_[i % win];
                        right[i] = stutterBufR_[i % win];
                    }
                } else if (((audioSampleCursor_ / 4096) & 7u) == 5u) {
                    stutterBufL_.assign(left, left + win);
                    stutterBufR_.assign(right, right + win);
                }
                break;
            }
            case AudioBlast::Kind::ChannelSwap:
                for (size_t i = 0; i < frames; ++i) std::swap(left[i], right[i]);
                break;
        }
    }
    audioSampleCursor_ += frames;
    // Built-in safety limiter (like RTC's Volume Limiter) so corrupted audio never clips or harms ears.
    for (size_t i = 0; i < frames; ++i) {
        left[i] = std::clamp(std::tanh(left[i]), -0.95f, 0.95f);
        right[i] = std::clamp(std::tanh(right[i]), -0.95f, 0.95f);
    }
}

} // namespace Hydrogen::Runtime
