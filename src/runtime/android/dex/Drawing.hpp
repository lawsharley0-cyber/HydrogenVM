// What android.graphics does in C (Skia) on a phone: the native methods of Android's own Canvas, Paint, Bitmap, Path and
// Matrix, whose Java part is in the boot library (boot/java/android/graphics). Drawn by runtime/graphics.
#pragma once
#include "runtime/android/dex/Machine.hpp"
#include "runtime/graphics/Graphics.hpp"

namespace Hydrogen::Runtime::Android::Dex {

// Roboto as a font file: 0 regular, 1 bold, 2 italic.
std::vector<uint8_t> robotoFile(int which);

// What belongs to a Bitmap: its pixels, kept as premultiplied RGBA whatever its Config says.
struct Picture {
    Graphics::ImagePtr image;
    int32_t config = 6;             // Bitmap.Config.nativeInt: 2 ALPHA_8, 4 RGB_565, 5 ARGB_4444, 6 ARGB_8888
    bool alpha = true;
    uint32_t generation = 1;        // another number after each change
    std::vector<uint8_t> bytes() const;              // as its Config lays them out, row by row
    void setBytes(std::span<const uint8_t> from);
    int32_t pixelBytes() const { return config == 2 ? 1 : config == 6 ? 4 : 2; }
};

class Drawing {
public:
    Drawing();
    ~Drawing();
    std::optional<Value> invoke(Machine& machine, std::u16string_view owner, std::u16string_view name, std::u16string_view signature,
                                bool isStatic, std::span<const Value> args);
    bool has(std::u16string_view owner, std::u16string_view name, std::u16string_view signature) const;
    int32_t typeface(std::vector<uint8_t> file);   // what Typeface.java keeps for the font in a file; 0 if it isn't one
    std::shared_ptr<Picture> pictureOf(Machine& machine, uint32_t bitmap);   // null: not a Bitmap, or a recycled one
    std::shared_ptr<Picture> pictureOf(int32_t handle);   // by Bitmap.java's mNativeBitmap
    // A new Bitmap. `chunk`: how a nine-patch stretches (the npTc part of its PNG), or nothing.
    uint32_t newBitmap(Machine& machine, std::shared_ptr<Picture> picture, bool isMutable, int32_t density, std::span<const uint8_t> chunk = {});

    // What an AssetManager has open under a number ("Boot into Android"; a game's pictures come as streams).
    void setAssets(std::function<std::vector<uint8_t>(int32_t)> read);

    struct State;
private:
    std::unique_ptr<State> state_;
};

// A picture file, and what its PNG says about stretching: laid out as NinePatch.java wants it, with its padding.
struct Decoded {
    Graphics::ImagePtr image;
    std::vector<uint8_t> chunk;
    int32_t padding[4] = {};        // left, top, right, bottom
    const char* mime = "";
};
Decoded decodePicture(std::span<const uint8_t> file);

} // namespace Hydrogen::Runtime::Android::Dex
