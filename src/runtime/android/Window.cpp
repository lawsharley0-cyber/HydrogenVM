// Pictures that a game draws without OpenGL: a Canvas on its surface (SurfaceHolder.lockCanvas), shown on the phone's
// screen.
#include "runtime/android/JavaViews.hpp"
#include "runtime/android/Surface.hpp"
#include "runtime/gl/ScreenEffect.hpp"
#include "runtime/graphics/Graphics.hpp"
#include <algorithm>
#include <cstring>

namespace Hydrogen::Runtime::Android {
namespace {

// Turned as placeSurface does where the app's screen is upright and the game lies on its side.
void showPixels(Process& p, const uint8_t* rgba, int w, int h, bool portrait) {
    if (!p.config().present) return;
    if (portrait || !p.config().rotateAndroidReadback) {
        p.config().present(rgba, w, h);
    } else {
        std::vector<uint32_t> out(size_t(w) * size_t(h));
        for (int y = 0; y < w; ++y)   // (x, y) on the screen is (y, h - 1 - x) of the surface
            for (int x = 0; x < h; ++x) std::memcpy(&out[size_t(y) * size_t(h) + size_t(x)], rgba + (size_t(h - 1 - x) * size_t(w) + size_t(y)) * 4, 4);
        p.config().present(reinterpret_cast<const uint8_t*>(out.data()), h, w);
    }
}

struct Screen {
    explicit Screen(Process&) {}
    struct Part { jobject view; Graphics::ImagePtr picture; Place place; };
    std::mutex mutex;
    std::vector<Part> parts;   // the surfaces that have been drawn to, the farthest first
    std::shared_ptr<const Graphics::Image> window; // the views over them
    std::atomic<bool> gl{false};           // the game draws with OpenGL, which shows the views too
};

void showAll(Process& p, const Screen& screen, const Surface& s) {
    std::vector<uint8_t> all(size_t(s.width) * size_t(s.height) * 4);
    for (size_t i = 3; i < all.size(); i += 4) all[i] = 255;
    for (const auto& one : screen.parts) {
        const auto& [px, py, pw, ph] = one.place;
        for (int y = std::max(py, 0); y < std::min(py + ph, s.height); ++y) {
            const int from = int(int64_t(y - py) * one.picture->height / ph);
            for (int x = std::max(px, 0); x < std::min(px + pw, s.width); ++x)
                std::memcpy(all.data() + (size_t(y) * size_t(s.width) + size_t(x)) * 4,
                            one.picture->rgba.data() + (size_t(from) * size_t(one.picture->width) + size_t(int64_t(x - px) * one.picture->width / pw)) * 4, 3);
        }
    }
    if (screen.window && screen.window->rgba.size() == all.size()) {
        const uint8_t* over = screen.window->rgba.data();   // premultiplied
        for (size_t i = 0; i < all.size(); i += 4) {
            const unsigned left = 255u - over[i + 3];
            for (size_t k = 0; k < 3; ++k) all[i + k] = uint8_t(std::min(255u, over[i + k] + (all[i + k] * left + 127) / 255));
        }
    }
    showPixels(p, all.data(), s.width, s.height, s.portrait);
}

} // namespace

void showSurface(Process& p, jobject view, const Graphics::Image& picture, Place place) {
    const Surface s = surfaceFor(p);
    auto& screen = p.service<Screen>();
    std::lock_guard lock(screen.mutex);
    const auto at = std::find_if(screen.parts.begin(), screen.parts.end(), [&](const auto& one) { return one.view == view; });
    const bool alone = screen.parts.empty() || (screen.parts.size() == 1 && at != screen.parts.end());
    if (!screen.window && alone && place.x == 0 && place.y == 0 && picture.width == s.width && picture.height == s.height) {
        if (at == screen.parts.end()) screen.parts.push_back({view, std::make_shared<Graphics::Image>(picture), place});
        else at->place = place;
        showPixels(p, picture.rgba.data(), s.width, s.height, s.portrait);
    } else {
        auto kept = std::make_shared<Graphics::Image>(picture);
        if (at == screen.parts.end()) screen.parts.push_back({view, kept, place});
        else at->picture = kept, at->place = place;
        showAll(p, screen, s);
    }
    p.perf().gameSwaps++;
    p.perf().notePresented();
}
void showWindow(Process& p, std::shared_ptr<const Graphics::Image> picture) {
    auto& screen = p.service<Screen>();
    std::lock_guard lock(screen.mutex);
    const bool was = screen.window != nullptr;
    screen.window = std::move(picture);
    if (screen.gl) return p.effects().cover(screen.window);
    if (!was && !screen.window) return;
    showAll(p, screen, surfaceFor(p));
    p.perf().gameSwaps++;
    p.perf().notePresented();
}
bool overGl(Process& p) { return p.service<Screen>().gl; }
void noteGlFrame(Process& p) {
    auto& screen = p.service<Screen>();
    if (screen.gl) return;
    std::lock_guard lock(screen.mutex);
    screen.gl = true;
    p.effects().cover(screen.window);
    if (screen.window) p.service<Tree::Views>().draw = true;   // without what was behind them
}
void dropSurface(Process& p, jobject view) {
    auto& screen = p.service<Screen>();
    std::lock_guard lock(screen.mutex);
    std::erase_if(screen.parts, [&](const auto& one) { return one.view == view; });
}

} // namespace Hydrogen::Runtime::Android
