// HydrogenVM — the clock a game lives by.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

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

    // Another of the phone's clocks, as far ahead or behind as this one: the date, for one. Never read the two by themselves
    // and add them up: a thread that is held up in between would see time go back.
    class Beside {
    public:
        explicit Beside(int64_t (*phoneNs)()) : phoneNs_(phoneNs) {}
        int64_t nowNs() noexcept;
    private:
        int64_t (*phoneNs_)();
        std::atomic<int64_t> apart_{INT64_MIN};   // from the phone's steady clock
    };
    static int64_t monotonicNs() noexcept;   // CLOCK_MONOTONIC, which goes on while an iPhone sleeps

    // How long the phone has to wait until this clock shows `due`, and at most `slice`. A longer wait goes on in slices:
    // the speed can change in the middle of it, and a game that is closed must not be waited for.
    static duration until(time_point due, duration slice) noexcept;
    static duration untilNs(int64_t dueNs, duration slice) noexcept { return until(time_point(duration(dueNs)), slice); }
    static duration until(duration left, duration slice) noexcept;   // the same for `left` of this clock's time

    // Sleeps until this clock shows `due`, or `stop()` says so: that is asked after each slice. A new speed counts at once.
    template <class Stop> static void sleepUntil(time_point due, Stop stop, duration slice = std::chrono::milliseconds(5)) {
        while (!stop() && now() < due) nap(due, slice);
    }
    static void nap(time_point due, duration slice) noexcept;   // one slice of that, or less when the speed changes

    static constexpr double kSlowest = 0.1, kFastest = 8;
    static double speed() noexcept;
    static void setSpeed(double times) noexcept;
    static void reset() noexcept;   // the phone's time again, for the next game
};

// Fast forward goes as fast as the phone can run the game, and no faster. With a clock far ahead of the pictures, a game
// would see a few long steps instead of many short ones: things jump through walls, and the music is over before its level.
// Longer steps are fine to some length, though: a game that comes to 20 pictures a second doesn't stay at 1x, and one that
// comes to 90 gets near 4x, with steps as on a phone of its time that ran it at 24 a second.
class SpeedGovernor {
public:
    // `exactly`: whether this phone keeps up or not, as in the replay of a recording.
    void want(double times, bool exactly = false);
    double wanted() const;
    // A frame starts, or was shown. The first comes from a loop that HydrogenVM runs 60 times in each second of the game.
    // Shown frames count for a game that has a loop of its own: when no others start, or when another thread shows them.
    // Returns the speed to go on with.
    using Thread = std::thread::id;
    double tick(int64_t phoneNs, Thread by = std::this_thread::get_id()) { return count(phoneNs, by, true); }
    double shown(int64_t phoneNs, Thread by = std::this_thread::get_id()) { return count(phoneNs, by, false); }

    static constexpr double kTicksNeeded = 48, kShownNeeded = 20;   // in each second of the game
    static constexpr double kStillFine = 12, kFineUpTo = 2;         // so few are enough for up to this speed,
    static constexpr double kFilmLike = 24, kFilmLikeUpTo = 4;      // and so many for up to this one
    static constexpr int64_t kWindowNs = 250'000'000;
    static constexpr int kForgets = 4;   // windows without a picture, and the other thread doesn't draw any more

private:
    double count(int64_t phoneNs, Thread by, bool tick);
    mutable std::mutex mu_;
    double wanted_ = 1, speed_ = 1;
    int64_t since_ = 0;
    bool exactly_ = false;
    uint32_t ticks_ = 0, shown_ = 0, shownElsewhere_ = 0;
    int without_ = kForgets;   // windows since another thread showed a picture: a few of them are a thread that is stuck
    Thread ticker_;
};

// A speed that somebody typed, such as "0.5" or "2". Nothing if that is no number above 0.
std::optional<double> speedFrom(const std::string& number);

} // namespace Hydrogen::Runtime
