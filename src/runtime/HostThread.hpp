// HydrogenVM — a thread as the system knows it, to ask from outside whether it is asleep.
#pragma once
#include <cstdint>
#include <optional>

namespace Hydrogen::Runtime {

uint32_t hostThreadId();   // of the thread that asks. Never 0
// The CPU time in seconds that it has used so far, if it sleeps: in a wait, a lock or a read. Nothing while it runs or wants to.
std::optional<double> cpuTimeIfAsleep(uint32_t id);

} // namespace Hydrogen::Runtime
