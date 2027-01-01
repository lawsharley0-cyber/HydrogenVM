// HydrogenVM — libjnigraphics.so: a Java Bitmap's pixels for a game's native code (android/bitmap.h).
#include "runtime/android/Android.hpp"
#include "runtime/android/BionicInternal.hpp"
#include "runtime/android/Jni.hpp"
#include "runtime/android/dex/Drawing.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include "runtime/Support.hpp"
#include <mutex>
#include <unordered_map>

namespace Hydrogen::Runtime::Android {
namespace {

constexpr int32_t kBadParameter = -1, kAllocationFailed = -3;   // ANDROID_BITMAP_RESULT_*

// The pixels lie in the game's memory from the first lock to the last unlock, which brings them back to the Bitmap.
struct Locked {
    explicit Locked(Process&) {}
    struct One { std::shared_ptr<Dex::Picture> picture; GuestPtr pixels = 0; int times = 0; };
    std::mutex mutex;
    std::unordered_map<Dex::Picture*, One> all;
};

int32_t b_getInfo(Ctx& x, GuestPtr, GuestPtr bitmap, GuestPtr info) {
    const auto picture = Dex::pictureFromJni(x.proc, jni(x.proc), bitmap);
    if (!picture || !info) return kBadParameter;
    const uint32_t width = uint32_t(picture->image->width), height = uint32_t(picture->image->height);
    const uint32_t format = picture->config == 2 ? 8 : picture->config == 4 ? 4 : picture->config == 5 ? 7 : 1;   // A_8, 565, 4444, 8888
    const uint32_t values[] = {width, height, width * uint32_t(picture->pixelBytes()), format, 0};
    for (uint32_t i = 0; i < std::size(values); ++i) x.mem.write<uint32_t>(info + i * 4, values[i]);
    return 0;
}
int32_t b_lockPixels(Ctx& x, GuestPtr, GuestPtr bitmap, GuestPtr out) {
    auto picture = Dex::pictureFromJni(x.proc, jni(x.proc), bitmap);
    if (!picture) return kBadParameter;
    auto& locked = x.proc.service<Locked>();
    std::lock_guard lock(locked.mutex);
    auto& one = locked.all[picture.get()];
    if (!one.times) {
        const auto bytes = picture->bytes();
        one.pixels = x.proc.heap().alloc(uint32_t(std::max<size_t>(bytes.size(), 1)));
        if (!one.pixels) {
            locked.all.erase(picture.get());
            return kAllocationFailed;
        }
        x.mem.copyIn(one.pixels, bytes.data(), bytes.size());
        one.picture = std::move(picture);
    }
    ++one.times;
    if (out) x.mem.write<uint32_t>(out, one.pixels);
    return 0;
}
int32_t b_unlockPixels(Ctx& x, GuestPtr, GuestPtr bitmap) {
    const auto picture = Dex::pictureFromJni(x.proc, jni(x.proc), bitmap);
    if (!picture) return kBadParameter;
    auto& locked = x.proc.service<Locked>();
    std::lock_guard lock(locked.mutex);
    const auto at = locked.all.find(picture.get());
    if (at == locked.all.end()) return 0;   // as Android: one unlock too many is nothing
    std::vector<uint8_t> bytes(picture->image->rgba.size() / 4 * size_t(picture->pixelBytes()));
    if (x.mem.copyOut(at->second.pixels, bytes.data(), bytes.size(), Memory::kProtRead)) picture->setBytes(bytes);
    if (--at->second.times == 0) {
        x.proc.heap().free(at->second.pixels);
        locked.all.erase(at);
    }
    return 0;
}

} // namespace

void registerJniGraphics(Process& p) {
#define R(F, NAME, WHAT) supportDef<&F>(p, std::string("android:") + NAME, SupportStatus::Real, WHAT)
    R(b_getInfo, "AndroidBitmap_getInfo", "a Bitmap's size, row length and format");
    R(b_lockPixels, "AndroidBitmap_lockPixels", "a Bitmap's pixels in the game's memory");
    R(b_unlockPixels, "AndroidBitmap_unlockPixels", "what the game wrote there is the Bitmap's picture");
#undef R
}

} // namespace Hydrogen::Runtime::Android
