#pragma once
#include "runtime/Process.hpp"

namespace Hydrogen::Runtime {
// The local namespace contains send rights for synthetic kernel objects only.
// No receive rights or IPC endpoints are implied by these names.
constexpr uint32_t kTaskPort = 0x103, kHostPort = 0x203;
uint32_t acquireMachSendRight(Process& p, uint32_t name);
bool hasMachSendRight(Process& p, uint32_t name);
int32_t modifyMachSendRefs(Process& p, uint32_t task, uint32_t name, uint32_t right, int32_t delta);
uint32_t machSendRefs(Process& p, uint32_t name);
// Sends a guest fault to the handler installed with thread/task_set_exception_ports (thread
// first, then task) and waits for its reply, as the kernel does. True when the handler returned
// KERN_SUCCESS: `c` then holds the state to resume from. False when there is no handler or it
// declined, and the fault goes on to the signal handlers.
bool deliverMachException(Process& p, CPU::Cpu& c, uint32_t exception, uint32_t code0, uint32_t code1, bool write);
}
