// HydrogenVM — the clock a game lives by.
#include "runtime/GuestClock.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

namespace Hydrogen::Runtime {
namespace {

int64_t phoneNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Read many thousand times a second, by all of a game's threads, and changed by a finger now and then. The version is odd
// while the rest changes, and whoever sees another one after reading than before reads again.
std::atomic<uint32_t> g_version{0};
std::atomic<int64_t> g_changedAt{0}, g_lead{0};   // the phone's time of the last change, and the lead at that moment
std::atomic<double> g_speed{1};
std::mutex g_changing;

struct Reading { int64_t phone, lead; double speed; };
int64_t leadAt(int64_t phone, int64_t changedAt, int64_t lead, double speed) noexcept {
    return speed == 1 ? lead : lead + int64_t(std::floor(double(phone - changedAt) * (speed - 1)));
}
Reading read() noexcept {
    for (;;) {
        const uint32_t version = g_version.load(std::memory_order_acquire);
        if (version & 1) { std::this_thread::yield(); continue; }
        const int64_t changedAt = g_changedAt.load(std::memory_order_relaxed), lead = g_lead.load(std::memory_order_relaxed);
        const double speed = g_speed.load(std::memory_order_relaxed);
        const int64_t phone = phoneNs();
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_version.load(std::memory_order_relaxed) == version) return {phone, leadAt(phone, changedAt, lead, speed), speed};
    }
}
template <class Lead> void change(double speed, Lead lead) noexcept {
    std::lock_guard<std::mutex> lk(g_changing);
    g_version.fetch_add(1, std::memory_order_acq_rel);
    std::atomic_thread_fence(std::memory_order_release);
    const int64_t phone = phoneNs();
    g_lead.store(lead(phone), std::memory_order_relaxed);
    g_changedAt.store(phone, std::memory_order_relaxed);
    g_speed.store(speed, std::memory_order_relaxed);
    g_version.fetch_add(1, std::memory_order_release);
}

} // namespace

GuestClock::time_point GuestClock::now() noexcept {
    const Reading r = read();
    return time_point(duration(r.phone + r.lead));
}
int64_t GuestClock::leadNs() noexcept { return read().lead; }
double GuestClock::speed() noexcept { return g_speed.load(std::memory_order_relaxed); }

GuestClock::duration GuestClock::until(time_point due, duration slice) noexcept {
    return due == time_point::max() ? slice : until(due - now(), slice);
}
GuestClock::duration GuestClock::until(duration left, duration slice) noexcept {
    if (left.count() <= 0) return duration(0);
    // Rounded up: a wait that ends a moment too soon is another turn for nothing.
    const double phone = std::ceil(double(left.count()) / speed());
    return phone >= double(slice.count()) ? slice : duration(int64_t(phone));
}

void GuestClock::setSpeed(double times) noexcept {
    if (!(times > 0)) return;
    times = std::clamp(times, kSlowest, kFastest);
    if (times == speed()) return;
    change(times, [](int64_t phone) {
        return leadAt(phone, g_changedAt.load(std::memory_order_relaxed), g_lead.load(std::memory_order_relaxed), g_speed.load(std::memory_order_relaxed));
    });
}
void GuestClock::reset() noexcept { change(1, [](int64_t) { return int64_t(0); }); }

void SpeedGovernor::want(double times) {
    std::lock_guard<std::mutex> lk(mu_);
    wanted_ = speed_ = times;
    since_ = 0;
}
double SpeedGovernor::wanted() const {
    std::lock_guard<std::mutex> lk(mu_);
    return wanted_;
}
double SpeedGovernor::count(int64_t phoneNs, bool tick) {
    std::lock_guard<std::mutex> lk(mu_);
    if (wanted_ <= 1) return speed_;
    if (!since_) { since_ = phoneNs; ticks_ = shown_ = 0; return speed_; }   // the start of the window isn't a frame in it
    ++(tick ? ticks_ : shown_);
    const int64_t gone = phoneNs - since_;
    if (gone < kWindowNs) return speed_;
    // The fastest at which this many frames would have been enough.
    const double possible = double(ticks_ ? ticks_ : shown_) * 1e9 / double(gone) / (ticks_ ? kTicksNeeded : kShownNeeded);
    if (possible < speed_) speed_ = std::max(1.0, possible);
    else if (possible > speed_ * 1.1) speed_ = std::min(wanted_, speed_ * 1.25);   // up again in small steps
    since_ = phoneNs;
    ticks_ = shown_ = 0;
    return speed_;
}

} // namespace Hydrogen::Runtime
