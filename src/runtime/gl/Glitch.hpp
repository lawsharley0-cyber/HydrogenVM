// HydrogenVM — Corruption Mode, on the way to the graphics chip (see runtime/Corruptor.hpp).
//
// Corners of models and what lies on them are changed in what the chip gets. The game's own arrays, buffers and pictures
// stay as they are, so "Clear" really brings all of it back. While the mode is on, a copy of each vertex buffer is kept for
// that; a picture that turns to garbage is another texture, in the game's place while something is drawn with it.
#pragma once
#include "runtime/Corruptor.hpp"
#include "runtime/gl/HostGLInternal.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <vector>

namespace Hydrogen::Runtime {

class Glitcher {
public:
    explicit Glitcher(Process& p) : p_(p) {}

    // What the game does, told before the chip gets it. Only while the mode is on.
    void bindsTexture(HostGL::HostContext* hc, uint32_t name);
    void activeTexture(HostGL::HostContext* hc, uint32_t unit);
    void uploadsTexture(HostGL::HostContext* hc, uint32_t name, int width, int height, bool filled);
    void changesTexture(HostGL::HostContext* hc, uint32_t name);
    void deletesTexture(HostGL::HostContext* hc, uint32_t name);
    void fillsBuffer(HostGL::HostContext* hc, uint32_t target, size_t size, const void* data);
    void fillsPart(HostGL::HostContext* hc, uint32_t target, size_t offset, size_t size, const void* data);
    void deletesBuffer(HostGL::HostContext* hc, uint32_t name);
    // OpenGL ES 1: where the corners are, and where on the picture they lie.
    void points(HostGL::HostContext* hc, bool toPicture, int size, uint32_t type, int stride, const void* data);

    uint32_t key(HostGL::HostContext* hc);   // of what is drawn next: its picture

    struct Draw { int first = 0, count = 0; uint32_t type = 0; const void* indices = nullptr; };   // type 0: one corner after the other
    void draws(HostGL::HostContext* hc, const Draw& d, const std::function<void()>& work);

private:
    struct Buffer {
        std::vector<uint8_t> was;                     // as the game has it
        std::set<std::pair<int64_t, uint32_t>> done;  // what is broken in the chip's one: (where, how) of the corners
    };
    struct Texture { int width = 0, height = 0; bool filled = false; int changes = 0; uint32_t garbage = 0; uint32_t version = 0; };
    struct Layout { int size = 0; uint32_t type = 0; int stride = 0; const uint8_t* data = nullptr; uint32_t buffer = 0; int location = -1; bool normalized = false; bool on = false; };
    struct Held { uint32_t unit[8] = {}; uint32_t active = 0; Layout corners, picture; std::unordered_map<uint32_t, std::pair<int, int>> programs; };   // of a context
    struct Group { std::unordered_map<uint32_t, Buffer> buffers; std::map<uint32_t, Texture> textures; uint32_t version = 0, frame = 0, drawsNow = 0, drawsBefore = 0; };

    Layout attribute(HostGL::HostContext* hc, int location);
    std::pair<int, int> namesOf(HostGL::HostContext* hc, Held& held, uint32_t program);
    void putBack(HostGL::HostContext* hc, Group& g);
    void breakBuffer(HostGL::HostContext* hc, Group& g, const Layout& l, Corruptor::Kind kind, const Corruptor::Glitches& all);
    bool breakArray(HostGL::HostContext* hc, Group& g, const Draw& d, Layout& l, Corruptor::Kind kind, const Corruptor::Glitches& all, uint32_t key, std::vector<uint8_t>& own);
    bool change(uint8_t* data, size_t bytes, size_t stride, int size, uint32_t type, Corruptor::Kind kind, const Corruptor::Glitches& all, uint32_t key) const;
    uint32_t garbageFor(HostGL::HostContext* hc, Group& g, uint32_t name, const Corruptor::Glitches& all, uint32_t version);

    Process& p_;
    std::recursive_mutex mu_;
    std::unordered_map<uint32_t, Group> groups_;             // by sharegroup
    std::unordered_map<HostGL::HostContext*, Held> held_;
    size_t kept_ = 0;                                        // bytes in all copies of buffers
    uint32_t madeIn_ = 0;                                    // the picture in which a texture was made last
};

} // namespace Hydrogen::Runtime
