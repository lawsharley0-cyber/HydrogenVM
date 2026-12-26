// A still picture of the game as the player sees it: the frame that the graphics chip drew, the UIKit layer over it, and
// the way the phone is held, put together into one upright image. No Process here: tests/runner/PictureTests.cpp tests it.
#pragma once
#include <cstdint>
#include <vector>

namespace Hydrogen::Runtime {

struct Pixels {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;   // 4 bytes a pixel, no padding
    bool bottomUp = false;       // the first row is the lowest, as OpenGL reads it
    bool empty() const { return width <= 0 || height <= 0 || rgba.size() < size_t(width) * size_t(height) * 4; }
};

// `drawn`: what the graphics chip drew, on the guest's portrait screen at `unit` (see Platform::layerGeometry), or empty.
// `overlay`: the composited UIKit frame with that screen's shape, premultiplied, or empty. `screenW` x `screenH`: that screen.
// `interfaceOrientation`: UIKit's number for how the game is held. The longer side of the answer is `longSide` pixels at
// most. Empty when there is nothing to show, or one colour all over: a loading screen says nothing about a save.
Pixels stillPicture(const Pixels& drawn, const float unit[6], const Pixels& overlay, float screenW, float screenH,
                    int interfaceOrientation, int longSide);

} // namespace Hydrogen::Runtime
