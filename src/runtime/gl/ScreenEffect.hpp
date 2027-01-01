// HydrogenVM — what "Chaos mode" and the player's own rules do to the picture for a while: giant pixels, waves, a negative.
// Unlike a look (Finish.hpp) it comes and goes while the game runs, and it goes over the finished picture of any game.
#pragma once
#include "runtime/gl/Picture.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace Hydrogen::Runtime {
class Process;
namespace HostGL { struct HostContext; }
}
namespace Hydrogen::Graphics { struct Image; }
namespace Hydrogen::Runtime {

enum class ScreenEffect : uint8_t { None, GiantPixels, OldFilm, Negative, Rainbow, Waves, Bubble, Mirror, Heat, Pocket, Dream, kCount };
// "pixels", "film", "negative", "rainbow", "waves", "bubble", "mirror", "heat", "pocket", "dream"; anything else is none.
ScreenEffect screenEffectNamed(const std::string& name);

// `seconds`: how long it has been there. Alpha is premultiplied, as UIKit draws.
void applyScreenEffect(uint8_t* rgba, int width, int height, ScreenEffect effect, float seconds);

class ScreenEffects {
public:
    explicit ScreenEffects(Process& p);
    ~ScreenEffects();
    void set(ScreenEffect effect);                  // from any thread
    ScreenEffect now() const { return effect_.load(std::memory_order_relaxed); }
    float seconds() const;
    // On the thread that shows a picture, before it is shown: over the renderbuffer `drawn`.
    void draw(HostGL::HostContext* hc, uint32_t drawn, int width, int height);
    // A picture that lies over every frame of the game, as large as the screen: an Android game's own buttons and texts.
    // Premultiplied; null takes it away. From any thread.
    void cover(std::shared_ptr<const Graphics::Image> picture);
    void forget(uint32_t guestSharegroup = 0);      // its contexts go away. 0: all of them
    // What UIKit drew, on its way to the screen. Not where the graphics chip did it a moment ago already.
    const uint8_t* over(const uint8_t* rgba, int width, int height);

private:
    struct Studio;
    Process& p_;
    std::atomic<ScreenEffect> effect_{ScreenEffect::None};
    std::atomic<int64_t> since_{0}, onChip_{0};
    std::shared_ptr<const Graphics::Image> cover_;   // under studioMu_
    std::atomic<bool> covered_{false};
    std::vector<uint8_t> copy_;
    std::mutex studioMu_;
    std::unique_ptr<Studio> studio_;
};

} // namespace Hydrogen::Runtime
