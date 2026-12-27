// The last step before the screen: "Sharper 2D" and the looks that a player can choose for a game. The game draws as it
// always did; what it drew is enlarged and coloured on its way to the display, and the game never knows.
//
// The same maths exists twice. `finishPicture` runs on the processor: for the preview, for games that UIKit draws, and to
// check the other one, `finishingPlatform`, which does it on the graphics chip (FinishPlatform.cpp).
#pragma once
#include "runtime/gl/HostGL.hpp"
#include "runtime/gl/Picture.hpp"

#include <functional>
#include <memory>
#include <string>

namespace Hydrogen::Runtime {

enum class Look : uint8_t { None, Vivid, OldTv, Comic, Protan, Deutan, Tritan };   // the last three: for colour-blind players

struct Finish {
    Look look = Look::None;
    bool sharp = false;   // edges that were drawn for a small screen are followed when the picture is enlarged
    bool any() const { return sharp || look != Look::None; }
    // Only the colours change, each pixel by itself.
    bool colourOnly() const { return !sharp && look != Look::OldTv && look != Look::Comic; }
    bool operator==(const Finish&) const = default;
};
// "vivid", "old-tv", "comic", "protan", "deutan", "tritan"; anything else is none.
Look lookNamed(const std::string& name);

// How often a picture of `width` x `height` is enlarged for a display whose short side has `displayShort` pixels: whole
// numbers, so that every pixel of the game becomes equally large. The rest of the way is the display's.
int finishFactor(int width, int height, int displayShort);
// How often a picture whose short side has `side` pixels has to be enlarged so that the display stretches it by a sixteenth at
// most. That is less than anyone sees: 640 pixels twice are enough for 1320, and three times are more than twice the work.
inline int enoughFor(int side, int displayShort) { return side > 0 && displayShort > 0 ? std::max(1, (displayShort - displayShort / 16 + side - 1) / side) : 1; }

// `up`: which side of the picture is up for the player, in quarter turns clockwise from its first row (its last, if the
// picture is bottomUp, counts the same way: the player's up is what matters, not the order in memory).
Pixels finishPicture(const Pixels& game, Finish finish, int factor, int up = 0);
// The colours of a picture with premultiplied alpha, in place. Only for looks that are `colourOnly`; sharpness is left alone.
void finishColours(uint8_t* rgba, size_t pixels, Look look);

// The fragment shaders, for a context of OpenGL ES 2. `enlargeShader` makes the larger picture (uniforms: the texture `game`,
// `texel`: 1 / its size, `ratio`: its size / the target's). `lookShader` sharpens and colours it (`game`, `pixel`: 1 / the
// target's size, `period` and `reach` as below, `up`: the player's up in the target, x to the right and y up).
std::string enlargeShader();
std::string lookShader(Finish finish);
struct FinishNumbers {
    float period = 4;   // old TV: pixels from one line to the next
    float reach = 1;    // comic: how far apart the pixels are that are compared for an outline
};
FinishNumbers finishNumbers(int outWidth, int outHeight);

// A platform that shows `inner`'s drawables finished. The game draws into a buffer of its own; a second context, which shares
// that buffer, makes the picture for the screen, so nothing that the game set in its context is ever touched.
// `displayShort`: see finishFactor. `heldAs`: UIKit's number for how the game is held; an old television has its lines from
// left to right for the player. `coloursLater`: whoever puts a frame together that can't be shown directly calls
// `finishColours` for all of it, so `finished` leaves the colours of a look that is only colours to them.
std::shared_ptr<HostGL::Platform> finishingPlatform(std::shared_ptr<HostGL::Platform> inner, Finish finish, int displayShort,
                                                    std::function<int()> heldAs = {}, bool coloursLater = false);
// The quarter turns for finishPicture's `up`: `unit` is the drawable's place on the screen (Platform::layerGeometry).
int upFor(const float unit[6], int interfaceOrientation);

} // namespace Hydrogen::Runtime
