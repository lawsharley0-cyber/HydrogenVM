// HydrogenVM — the clock a game lives by.
#pragma once
#include <chrono>
#include <cstdint>
#include <mutex>

namespace Hydrogen::Runtime {

// The phone's steady clock, until the player picks slow motion or fast forward. From then on it runs at that speed, and gets
// ahead of the phone's or falls behind. It never jumps and never goes back.
//
// Every time that a game can read goes by it (guestWallNowNs() too), and so does every wait that a game asks for. What is
// the phone's own stays on std::chrono::steady_clock: watchdogs, logs, the internet's deadlines, how long a finger is down.
// One game has its own speed at a time, like its date (Session.hpp).
struct GuestClock {
    using rep = int64_t;
    using period = std::nano;
    using duration = std::chrono::nanoseconds;
    using time_point = std::chrono::time_point<GuestClock>;
    static constexpr bool is_steady = true;

    static time_point now() noexcept;
    static int64_t nowNs() noexcept { return now().time_since_epoch().count(); }
    static double seconds() noexcept { return double(nowNs()) / 1e9; }
    static int64_t leadNs() noexcept;   // how far it is ahead of the phone's

    // How long the phone has to wait until this clock shows `due`, and at most `slice`. A longer wait goes on in slices:
    // the speed can change in the middle of it, and a game that is closed must not be waited for.
    static duration until(time_point due, duration slice) noexcept;
    static duration untilNs(int64_t dueNs, duration slice) noexcept { return until(time_point(duration(dueNs)), slice); }
    static duration until(duration left, duration slice) noexcept;   // the same for `left` of this clock's time

    static constexpr double kSlowest = 0.1, kFastest = 8;
    static double speed() noexcept;
    static void setSpeed(double times) noexcept;
    static void reset() noexcept;   // the phone's time again, for the next game
};

// Fast forward goes as fast as the phone can run the game, and no faster. With a clock far ahead of the pictures, a game
// would see a few long steps instead of many short ones: things jump through walls, and the music is over before its level.
class SpeedGovernor {
public:
    void want(double times);
    double wanted() const;
    // A frame starts, or was shown. `ticks` come from a loop that HydrogenVM runs 60 times in each second of the game;
    // shown frames only count for a game that runs its own loop. Returns the speed to go on with.
    double tick(int64_t phoneNs) { return count(phoneNs, true); }
    double shown(int64_t phoneNs) { return count(phoneNs, false); }

    static constexpr double kTicksNeeded = 48, kShownNeeded = 20;   // in each second of the game
    static constexpr int64_t kWindowNs = 250'000'000;

private:
    double count(int64_t phoneNs, bool tick);
    mutable std::mutex mu_;
    double wanted_ = 1, speed_ = 1;
    int64_t since_ = 0;
    uint32_t ticks_ = 0, shown_ = 0;
};

} // namespace Hydrogen::Runtime
