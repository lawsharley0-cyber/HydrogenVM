// Turns of the run loop in which there was nothing to draw, for apps where that is usual (Android's own home screen): the
// watcher for stalls then doesn't take the quiet for a game that hangs.
#pragma once
#include <atomic>
#include <cstdint>

namespace Hydrogen::Runtime {
class Process;
struct QuietTurns {
    explicit QuietTurns(Process&) {}
    std::atomic<uint64_t> count{0};
};
}  // namespace Hydrogen::Runtime
