// HydrogenVM — "Catch pictures": every picture is seen when the game hands it to the graphics chip, whatever file it came
// from. So the pictures of games that pack everything (Unreal Engine, Unity) can be looked at and swapped, too.
//
// A picture is known by its content, so a swap finds it again in the next start. The player's pictures are files in one
// folder, which the app fills: KEY.png is what the player wants there, KEY-was.png what the game has, KEY.txt what the engine
// has to know about it. The game never knows: it goes on using its texture, which has another picture.
#pragma once
#include "runtime/gl/Picture.hpp"

#include <array>
#include <atomic>
#include <functional>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace Hydrogen::Runtime {
class Process;
namespace HostGL { struct HostContext; }

class PictureCatcher {
public:
    explicit PictureCatcher(Process& p) : p_(p) {}

    // From any host thread. `watch` first: what the game draws with from then on counts as "on the screen".
    void watch();
    struct Caught {
        std::string key;
        int width = 0, height = 0;
        bool onScreen = false, swapped = false;
        Pixels small;                 // no side longer than kSmall
    };
    static constexpr int kSmall = 96;
    static constexpr size_t kMostCaught = 300;
    std::vector<Caught> look();       // while the game is paused. What is on the screen comes first, then the largest
    bool save(const std::string& key);   // while paused: writes KEY-was.png and KEY.txt into the folder
    // The files in the folder changed: textures that the game has already get their new picture, or their own one back.
    // While paused, returns how many changed. Before the game starts it only reads the folder.
    size_t reload();
    size_t swaps() const { std::lock_guard lk(mu_); return swaps_.size(); }

    // From HostGL, on the thread of the game that draws. `true`: it was done here, with another picture.
    struct Upload {
        int level = 0, width = 0, height = 0;
        uint32_t internalFormat = 0, format = 0, type = 0;   // format 0: compressed, `bytes` long
        const uint8_t* data = nullptr;
        size_t bytes = 0;
    };
    bool uploads(HostGL::HostContext* hc, uint32_t texture, const Upload& up);
    // Into a part of a texture. `whole` as above; else the texture is one that the game goes on changing.
    bool uploadsPart(HostGL::HostContext* hc, uint32_t texture, bool whole, const Upload& up);
    void binds(uint32_t sharegroup, uint32_t texture);
    bool watching() const { return watching_.load(std::memory_order_relaxed); }
    void deletes(uint32_t sharegroup, uint32_t texture);
    void forget(uint32_t sharegroup);                    // all of its textures are gone
    void framed(HostGL::HostContext* hc);   // the game showed a picture

private:
    struct Texture {
        uint32_t context = 0, name = 0;                  // the guest's context that made it
        int width = 0, height = 0;                       // of the picture, which may lie in the corner of a larger texture
        int fullWidth = 0, fullHeight = 0;               // of the texture
        std::array<uint64_t, 13> level{};                // the content of each, 0: none
        bool changing = false, hasColour = true;
        uint64_t shown = 0;                              // the Swap::stamp that is in it now, 0: the game's own
        bool onScreen = false;
    };
    struct Swap { std::string key; bool premultiplied = false; uint64_t stamp = 0; std::shared_ptr<Pixels> picture; };
    bool uploads(HostGL::HostContext* hc, uint32_t texture, const Upload& up, int fullWidth, int fullHeight);
    static std::string keyOf(uint64_t id, int width, int height);
    std::shared_ptr<Pixels> pictureOf(Swap& swap);       // under mu_
    void readFolder();                                   // under mu_
    void put(HostGL::HostContext& hc, Texture& t, const Pixels& picture, bool premultiplied, int onlyLevel);
    bool inOwnContext(const std::function<void(HostGL::HostContext&)>& work);
    Pixels read(HostGL::HostContext& own, const Texture& t, int width, int height);

    Process& p_;
    mutable std::mutex mu_;
    std::map<uint64_t, Texture> textures_;               // sharegroup << 32 | name
    std::unordered_map<uint64_t, std::shared_ptr<Swap>> swaps_;   // by content, for each size that the game may load
    size_t held_ = 0;                                    // bytes of the pictures that are in memory
    std::atomic<bool> watching_{false}, rebind_{false}, asksHeld_{false};   // framed() does the last two, once
};

} // namespace Hydrogen::Runtime
