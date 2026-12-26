// HydrogenVM — the waits of a guest thread (see Rest.hpp).
#include "runtime/Rest.hpp"

#include <atomic>
#include <cerrno>
#include <thread>

namespace Hydrogen::Runtime {
namespace {
std::atomic<const RestHooks*> g_hooks{nullptr};
}

void setRestHooks(const RestHooks& hooks) { g_hooks.store(&hooks, std::memory_order_release); }

RestScope::RestScope() noexcept {
    if (const RestHooks* hooks = g_hooks.load(std::memory_order_acquire)) thread_ = hooks->begin();
}
RestScope::~RestScope() {
    if (!thread_) return;
    const int error = errno;
    g_hooks.load(std::memory_order_acquire)->end(*thread_);
    errno = error;
}
void restFor(std::chrono::nanoseconds time) {
    resting([&] { std::this_thread::sleep_for(time); });
}
void restFor(std::condition_variable& cv, std::unique_lock<std::mutex>& lock, std::chrono::nanoseconds time) {
    {
        RestScope rest;
        cv.wait_for(lock, time);
        lock.unlock();   // others may need it while this thread stands still
    }
    lock.lock();
}

} // namespace Hydrogen::Runtime
