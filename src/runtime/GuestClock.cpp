// HydrogenVM — the clock a game lives by.
#include "runtime/GuestClock.hpp"
#include "runtime/Rest.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>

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
std::mutex g_napping;               // for g_changed alone, which wakes the sleepers when the speed changes
std::condition_variable g_changed;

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
    {
        std::lock_guard<std::mutex> lk(g_changing);
        g_version.fetch_add(1, std::memory_order_acq_rel);
        std::atomic_thread_fence(std::memory_order_release);
        const int64_t phone = phoneNs();
        g_lead.store(lead(phone), std::memory_order_relaxed);
        g_changedAt.store(phone, std::memory_order_relaxed);
        g_speed.store(speed, std::memory_order_relaxed);
        g_version.fetch_add(1, std::memory_order_release);
    }
    { std::lock_guard<std::mutex> lk(g_napping); }   // whoever saw the old version is asleep by now, and hears the call
    g_changed.notify_all();
}

} // namespace

GuestClock::time_point GuestClock::now() noexcept {
    const Reading r = read();
    return time_point(duration(r.phone + r.lead));
}
int64_t GuestClock::leadNs() noexcept { return read().lead; }
int64_t GuestClock::Beside::nowNs() noexcept {
    // The phone's two clocks can't be read at the same moment. How far they are apart is between `least` and `most`, and that
    // is a wide gap when the thread was held up in the middle: what is known already stays as long as it fits in.
    for (int tries = 0;; ++tries) {
        const int64_t before = phoneNs(), now = phoneNs_();
        const Reading r = read();
        const int64_t least = now - r.phone, most = now - before;
        int64_t known = apart_.load(std::memory_order_relaxed);
        if (known == INT64_MIN && most - least > 2'000 && tries < 20) continue;   // the first time, a good look
        int64_t apart = std::clamp(known, least, most);
        while (apart != known && !apart_.compare_exchange_weak(known, apart, std::memory_order_relaxed)) apart = std::clamp(known, least, most);
        return r.speed == 1 && r.lead == 0 ? now : r.phone + r.lead + apart;
    }
}
int64_t GuestClock::monotonicNs() noexcept {
    static Beside clock([] {
        timespec t{};
        ::clock_gettime(CLOCK_MONOTONIC, &t);
        return int64_t(t.tv_sec) * 1'000'000'000 + t.tv_nsec;
    });
    return clock.nowNs();
}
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
void GuestClock::nap(time_point due, duration slice) noexcept {
    const uint32_t version = g_version.load(std::memory_order_acquire);   // before the speed that the length goes by
    const duration length = until(due, slice);
    RestScope rest;   // before the lock, which is free again when this ends
    std::unique_lock<std::mutex> lk(g_napping);
    g_changed.wait_for(lk, length, [version] { return g_version.load(std::memory_order_acquire) != version; });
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

void SpeedGovernor::want(double times, bool exactly) {
    std::lock_guard<std::mutex> lk(mu_);
    exactly_ = exactly;
    wanted_ = speed_ = times;
    since_ = 0;
    without_ = kForgets;
}
double SpeedGovernor::wanted() const {
    std::lock_guard<std::mutex> lk(mu_);
    return wanted_;
}
double SpeedGovernor::count(int64_t phoneNs, Thread by, bool tick) {
    std::lock_guard<std::mutex> lk(mu_);
    if (wanted_ <= 1 || exactly_) return speed_;
    if (tick) ticker_ = by;
    if (!since_) { since_ = phoneNs; ticks_ = shown_ = shownElsewhere_ = 0; return speed_; }   // the start of the window isn't a frame in it
    ++(tick ? ticks_ : by == ticker_ ? shown_ : shownElsewhere_);
    const int64_t gone = phoneNs - since_;
    if (gone < kWindowNs) return speed_;
    // The fastest at which this many frames would have been enough.
    const auto enoughFor = [gone](uint32_t frames, double needed) {
        const double each = double(frames) * 1e9 / double(gone);
        return std::max({each / needed, std::min(each / kStillFine, kFineUpTo), std::min(each / kFilmLike, kFilmLikeUpTo)});
    };
    double possible = ticks_ ? enoughFor(ticks_, kTicksNeeded) : enoughFor(shown_ + shownElsewhere_, kShownNeeded);
    // The main loop has it easy in a game that draws on another thread: that one has to keep up too, and most of all when it
    // got nothing done.
    without_ = shownElsewhere_ ? 0 : std::min(without_ + 1, kForgets);
    if (ticks_ && without_ < kForgets) possible = std::min(possible, enoughFor(shownElsewhere_, kShownNeeded));
    if (possible < speed_) speed_ = std::max(1.0, possible);
    else if (possible > speed_ * 1.1) speed_ = std::min(wanted_, speed_ * 1.25);   // up again in small steps
    since_ = phoneNs;
    ticks_ = shown_ = shownElsewhere_ = 0;
    return speed_;
}

std::optional<double> speedFrom(const std::string& number) {
    char* end = nullptr;
    const double times = std::strtod(number.c_str(), &end);
    if (number.empty() || end != number.c_str() + number.size() || !std::isfinite(times) || times <= 0) return std::nullopt;
    return times;
}

} // namespace Hydrogen::Runtime
