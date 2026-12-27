// HydrogenVM — the waits of a guest thread.
//
// Sometimes nothing of a game may move for a moment: when someone looks into its lists and objects, which have no lock
// (Process::OtherThreadsPaused::atRest). A thread that is told to pause stops at its next guest instruction. But it may be
// inside a function of ours, and then it goes on until that returns. If that function only waits (a lock, a sleep, a message),
// it says so with one of these. Then the thread counts as standing still, and it can't leave its wait before the other is done.
//
// So a wait of a guest thread goes through here. One that doesn't isn't wrong, but whoever needs a game that stands still has to
// wait until it is over. On threads that aren't the game's, these are plain waits.
#pragma once
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>

namespace Hydrogen::Runtime {

struct GuestThread;

// From Process. Programs that use only a part of the engine have none of it: there, all waits are plain ones.
struct RestHooks {
    GuestThread* (*begin)() noexcept;   // which of a game's threads this is. None, too, if it is in a wait already
    void (*end)(GuestThread&) noexcept;
};
void setRestHooks(const RestHooks& hooks);

// For exactly as long as the thread sleeps. Its end may take a while: no lock may be in hand there. Keeps errno.
class RestScope {
public:
    RestScope() noexcept;
    ~RestScope();
    RestScope(const RestScope&) = delete;
    RestScope& operator=(const RestScope&) = delete;
private:
    GuestThread* thread_ = nullptr;   // none: not a guest thread, or inside of another such scope
};

template <class Wait> auto resting(Wait&& wait) {
    RestScope rest;
    return wait();
}
void restFor(std::chrono::nanoseconds time);
// Like cv.wait_for(lock, time). The lock is free for a moment before this returns, so look again at what was waited for.
void restFor(std::condition_variable& cv, std::unique_lock<std::mutex>& lock, std::chrono::nanoseconds time);
template <class T> bool restUntilReady(std::future<T>& future, std::chrono::nanoseconds time) {
    return resting([&] { return future.wait_for(time); }) == std::future_status::ready;
}

} // namespace Hydrogen::Runtime
