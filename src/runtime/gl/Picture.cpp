#include "Picture.hpp"
#include <algorithm>
#include <cmath>

namespace Hydrogen::Runtime {
namespace {

const uint8_t* at(const Pixels& p, float x, float y) {   // from the top left, in pixels
    if (!(x >= 0) || !(y >= 0) || x >= float(p.width) || y >= float(p.height)) return nullptr;
    const int row = p.bottomUp ? p.height - 1 - int(y) : int(y);
    return p.rgba.data() + (size_t(row) * size_t(p.width) + size_t(x)) * 4;
}

} // namespace

Pixels stillPicture(const Pixels& drawn, const float unit[6], const Pixels& overlay, float screenW, float screenH,
                    int interfaceOrientation, int longSide) {
    if ((drawn.empty() && overlay.empty()) || !(screenW > 0) || !(screenH > 0) || longSide <= 0) return {};
    const bool sideways = interfaceOrientation == 3 || interfaceOrientation == 4;
    const float wide = sideways ? screenH : screenW, high = sideways ? screenW : screenH;
    // Never larger than what there is.
    const Pixels& source = drawn.empty() ? overlay : drawn;
    const float scale = std::min(float(longSide), float(std::max(source.width, source.height))) / std::max(wide, high);
    Pixels out;
    out.width = std::max(1, int(std::lround(wide * scale)));
    out.height = std::max(1, int(std::lround(high * scale)));
    out.rgba.resize(size_t(out.width) * size_t(out.height) * 4);

    const float det = unit[0] * unit[3] - unit[1] * unit[2];
    const bool placed = !drawn.empty() && std::fabs(det) > 1e-12f;
    // Several samples a pixel, as the picture is usually smaller than the screen.
    const int n = std::clamp(int(std::ceil(float(std::max(source.width, source.height)) / float(std::max(out.width, out.height)))), 1, 4);
    int low[3] = {255, 255, 255}, top[3] = {};
    for (int py = 0; py < out.height; ++py) {
        for (int px = 0; px < out.width; ++px) {
            int sum[3] = {};
            for (int s = 0; s < n * n; ++s) {
                const float u = (float(px) + (float(s % n) + 0.5f) / float(n)) / float(out.width);
                const float v = (float(py) + (float(s / n) + 0.5f) / float(n)) / float(out.height);
                // The same place on the portrait screen.
                float a = u, b = v;
                switch (interfaceOrientation) {
                    case 2: a = 1 - u; b = 1 - v; break;
                    case 3: a = 1 - v; b = u; break;
                    case 4: a = v; b = 1 - u; break;
                    default: break;
                }
                int color[3] = {};
                if (placed) {
                    const float dx = a - unit[4], dy = b - unit[5];
                    if (const uint8_t* c = at(drawn, (dx * unit[3] - dy * unit[2]) / det, (dy * unit[0] - dx * unit[1]) / det))
                        for (int i = 0; i < 3; ++i) color[i] = c[i];
                }
                if (!overlay.empty())
                    if (const uint8_t* c = at(overlay, a * float(overlay.width), b * float(overlay.height)))
                        for (int i = 0; i < 3; ++i) color[i] = std::min(255, c[i] + color[i] * (255 - c[3]) / 255);
                for (int i = 0; i < 3; ++i) sum[i] += color[i];
            }
            uint8_t* to = out.rgba.data() + (size_t(py) * size_t(out.width) + size_t(px)) * 4;
            for (int i = 0; i < 3; ++i) {
                to[i] = uint8_t(sum[i] / (n * n));
                low[i] = std::min(low[i], int(to[i]));
                top[i] = std::max(top[i], int(to[i]));
            }
            to[3] = 255;
        }
    }
    if (top[0] - low[0] < 12 && top[1] - low[1] < 12 && top[2] - low[2] < 12) return {};
    return out;
}

} // namespace Hydrogen::Runtime
