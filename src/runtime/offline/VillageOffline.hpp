// A private Clash of Clans 1.70: the village is on this device, and no server is asked for anything. The game applies all of
// its own rules, as it always did. What it lacks without Supercell's server of 2012 is somebody who keeps the village and
// hands it back, and that is all that this does.
#pragma once

#include <cstdint>
#include <memory>

namespace Hydrogen::Runtime { class Process; }

namespace Hydrogen::Runtime::Offline {

class VillageOffline {
public:
    /// Whether this is the program that it is made for. It goes by the program's code, which is the same in every copy.
    static bool knows(Process& process);
    explicit VillageOffline(Process& process);
    ~VillageOffline();
    uint16_t port() const;
    /// The village is saved when this returns.
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace Hydrogen::Runtime::Offline
