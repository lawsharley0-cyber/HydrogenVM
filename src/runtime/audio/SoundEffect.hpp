// HydrogenVM — what "Chaos mode" and the player's own rules do to a game's sound for a while: squeaky voices, a giant's, a robot.
// It goes over the finished mix, just before the phone plays it.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace Hydrogen::Runtime::Audio {

class SoundEffect {
public:
    enum Kind : uint8_t { None, Squeaky, Deep, Robot, Telephone };
    static Kind named(const std::string& name) {
        return name == "squeaky" ? Squeaky : name == "deep" ? Deep : name == "robot" ? Robot : name == "telephone" ? Telephone : None;
    }
    void set(Kind kind) { wanted_.store(kind, std::memory_order_relaxed); }   // from any thread

    // On the audio thread. No memory, no lock.
    void process(float* left, float* right, size_t frames, float rate) {
        const Kind kind = wanted_.load(std::memory_order_relaxed);
        if (kind != now_) { mix_ = 0; now_ = kind; }
        if (kind == None) { at_ = 0; if (filled_) { filled_ = false; line_ = {}; } return; }
        filled_ = true;
        const float fade = 1 / (0.03f * rate);   // no click at the beginning
        const float ratio = kind == Squeaky ? 1.7f : 0.62f, reach = 0.05f * rate;
        for (size_t i = 0; i < frames; ++i) {
            const float in[2] = {left[i], right[i]};
            float out[2] = {in[0], in[1]};
            const size_t w = at_++ % kLine;
            line_[0][w] = in[0]; line_[1][w] = in[1];
            if (kind == Squeaky || kind == Deep) {
                // Two heads run through what was just heard, faster or slower than it was written. Each is silent where it jumps.
                phase_ += (1 - ratio) / reach;
                phase_ -= std::floor(phase_);
                for (int c = 0; c < 2; ++c) {
                    out[c] = 0;
                    for (int head = 0; head < 2; ++head) {
                        float p = phase_ + 0.5f * float(head);
                        p -= std::floor(p);
                        const float gain = std::sin(p * kPi);
                        out[c] += read(c, w, p * reach + 1) * gain * gain;
                    }
                }
            } else if (kind == Robot) {
                turn_ += 55 / rate; turn_ -= std::floor(turn_);
                const float ring = std::sin(turn_ * 2 * kPi);
                for (int c = 0; c < 2; ++c) out[c] = (in[c] * ring + read(c, w, 0.012f * rate) * 0.5f) * 1.1f;
            } else {   // the small speaker of an old telephone: no lows, no highs, few steps
                const float one = (in[0] + in[1]) * 0.5f;
                low_ += (one - low_) * std::min(1.f, 2 * kPi * 400 / rate);
                high_ += ((one - low_) - high_) * std::min(1.f, 2 * kPi * 2600 / rate);
                out[0] = out[1] = std::round(std::clamp(high_ * 2.2f, -1.f, 1.f) * 40) / 40;
            }
            mix_ = std::min(1.f, mix_ + fade);
            left[i] = in[0] + (out[0] - in[0]) * mix_;
            right[i] = in[1] + (out[1] - in[1]) * mix_;
        }
    }

private:
    static constexpr size_t kLine = 8192;
    static constexpr float kPi = 3.14159265f;
    float read(int c, size_t w, float back) const {
        const auto whole = size_t(back);
        const float part = back - float(whole);
        const auto& l = line_[size_t(c)];
        return l[(w + kLine * 2 - whole) % kLine] * (1 - part) + l[(w + kLine * 2 - whole - 1) % kLine] * part;
    }
    std::atomic<Kind> wanted_{None};
    Kind now_ = None;
    std::array<std::array<float, kLine>, 2> line_{};
    size_t at_ = 0;
    float phase_ = 0, turn_ = 0, mix_ = 0, low_ = 0, high_ = 0;
    bool filled_ = false;
};

} // namespace Hydrogen::Runtime::Audio
