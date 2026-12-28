#pragma once
#include <memory>
#include <cstdint>
namespace Hydrogen::Runtime { class Process; }
namespace Hydrogen::Runtime::Offline {
// Session-owned localhost service. No Python, external network, guest patching
// or fake turn/checksum acknowledgement. Only the exact pinned executable.
class ClashOffline {
public:
    explicit ClashOffline(Process&);
    ~ClashOffline();
    uint16_t port() const;
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
// The Clash Royale that a player built with tools/build_clash_guest.py has its server inside. Those built before
// December 27, 2026 look at a home screen that isn't there when a save has no win yet, and crash at every start
// (#636). They get the answer that a newer one gives itself: not now. True if this is such a game.
bool mendClashGuest(Process&);
}
