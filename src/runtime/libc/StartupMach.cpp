// In-process Mach facilities for startup code: local ports and messages, exception-port
// metadata, and delivery of guest faults to an app's own exception handler. No host ports.
#include "runtime/Process.hpp"
#include "runtime/Support.hpp"
#include "MachPorts.hpp"
#include <array>
#include <deque>
#include <chrono>
#include <cstring>
#include <unordered_set>

namespace Hydrogen::Runtime {
namespace {
bool range(Ctx& x, uint32_t address, uint64_t size, uint8_t access) {
    if (!size) return true;
    const uint64_t end = uint64_t(address) + size;
    if (end > (1ull << 32)) return false;
    for (uint64_t page = address & ~4095u; page < end; page += 4096)
        if ((x.mem.protAt(uint32_t(page)) & access) != access) return false;
    return true;
}
bool task(Ctx& x, uint32_t name) { return name == kTaskPort && hasMachSendRight(x.proc, name); }
struct ExceptionAction { uint32_t port = 0, behavior = 0, flavor = 0; };
using ExceptionActions = std::array<ExceptionAction, 14>;
struct IPC {
    explicit IPC(Process&) {}
    std::mutex mu;
    std::condition_variable cv;
    uint32_t next = 0x20000;
    std::unordered_map<uint32_t, ExceptionActions> exceptionActions;
    std::unordered_map<uint32_t, std::deque<std::vector<uint8_t>>> receive;
    // Send-once reply ports made for exception messages: the handler's reply
    // (MACH_MSG_TYPE_MOVE_SEND_ONCE, no send right in the name space) goes here.
    std::unordered_set<uint32_t> replyPorts;
};
int32_t allocate(Ctx& x, uint32_t owner, uint32_t right, GuestPtr out) {
    if (!task(x, owner)) return 16;
    if (!range(x, out, 4, Memory::kProtWrite)) return 1;
    x.mem.write<uint32_t>(out, 0);
    if (right != 1) return 46; // Only receive-right allocation is implemented.
    auto& ipc = x.proc.service<IPC>(); std::lock_guard lock(ipc.mu);
    if (ipc.receive.size() >= 4096) return 6;
    const auto name = ipc.next++;
    ipc.receive.emplace(name, std::deque<std::vector<uint8_t>>{});
    x.mem.write<uint32_t>(out, name); return 0;
}
int32_t insert(Ctx& x, uint32_t owner, uint32_t name, uint32_t source, uint32_t disposition) {
    if (!task(x, owner)) return 16;
    auto& ipc = x.proc.service<IPC>(); std::lock_guard lock(ipc.mu);
    if (!ipc.receive.count(name)) return 15;
    if (source != name || disposition != 20) return 46; // MACH_MSG_TYPE_MAKE_SEND
    return acquireMachSendRight(x.proc, name) ? 0 : 19;
}
int32_t destroy(Ctx& x, uint32_t owner, uint32_t name) {
    if (!task(x, owner)) return 16;
    auto& ipc = x.proc.service<IPC>(); std::lock_guard lock(ipc.mu);
    if (!ipc.receive.erase(name)) return 15;
    for (auto& [target, actions] : ipc.exceptionActions)
        for (auto& action : actions) if (action.port == name) action.port = 0xffffffffu; // MACH_PORT_DEAD
    const auto refs = machSendRefs(x.proc, name);
    if (refs) modifyMachSendRefs(x.proc, owner, name, 0, -int32_t(refs));
    ipc.cv.notify_all(); return 0;
}
int32_t message(Ctx& x, GuestPtr buffer, uint32_t options, uint32_t sendSize, uint32_t receiveSize,
                uint32_t receiveName, uint32_t timeout, uint32_t) {
    auto& ipc = x.proc.service<IPC>();
    std::unique_lock lock(ipc.mu);
    if (options & 1) { // MACH_SEND_MSG. Complex messages/descriptors are unsupported.
        if (sendSize < 24 || sendSize > 65536 || !range(x, buffer, sendSize, Memory::kProtRead)) return 0x10000002;
        const uint32_t bits = x.mem.read<uint32_t>(buffer), length = x.mem.read<uint32_t>(buffer + 4);
        const uint32_t destination = x.mem.read<uint32_t>(buffer + 8);
        if ((bits & 0x80000000) || length < 24 || length > sendSize) return 0x10000010;
        // COPY_SEND to a port this task holds a send right for, or MOVE_SEND_ONCE to an
        // exception reply port (a MIG server's reply). No reply-right transfer either way.
        const bool toReply = ipc.replyPorts.count(destination) != 0;
        if ((bits & 0xff) != (toReply ? 18u : 19u) || x.mem.read<uint32_t>(buffer + 12)) return 0x1000000a;
        auto it = ipc.receive.find(destination);
        if (it == ipc.receive.end() || (!toReply && !hasMachSendRight(x.proc, destination))) return 0x10000003;
        if (it->second.size() >= 64) return 0x10000004;
        it->second.emplace_back(x.mem.host(buffer), x.mem.host(buffer) + length);
        ipc.cv.notify_all();
    }
    if (!(options & 2)) return 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
    for (;;) {
        auto it = ipc.receive.find(receiveName);
        if (it == ipc.receive.end()) return 0x10004002;
        if (!it->second.empty()) {
            const auto& msg = it->second.front();
            if (msg.size() > receiveSize) return 0x10004004;
            if (!range(x, buffer, msg.size(), Memory::kProtWrite)) return 0x10004001;
            x.mem.copyIn(buffer, msg.data(), msg.size());
            // Receive headers expose the destination as the local port, and the reply as remote.
            const auto reply = x.mem.read<uint32_t>(buffer + 12);
            const auto bits = x.mem.read<uint32_t>(buffer);
            x.mem.write<uint32_t>(buffer + 8, reply);
            x.mem.write<uint32_t>(buffer + 12, receiveName);
            // The reply right's disposition becomes the remote one; a complex message stays complex
            // (MIG servers check the bit before reading port descriptors).
            x.mem.write<uint32_t>(buffer, ((bits >> 8) & 0xff) | (bits & 0x80000000u));
            it->second.pop_front(); return 0;
        }
        if (x.proc.stopping()) return 0x10004005;
        if ((options & 0x100) && std::chrono::steady_clock::now() >= end) return 0x10004003;
        ipc.cv.wait_for(lock, std::chrono::milliseconds(10));
    }
}
// Exception handlers are stored per thread and for the task. A guest memory fault
// (EXC_BAD_ACCESS) is delivered to them as the kernel does (deliverMachException below);
// other exception types are not raised by the emulator.
// Public ABI: https://web.mit.edu/darwin/src/modules/xnu/osfmk/man/thread_get_exception_ports.html
constexpr uint32_t kExceptionMask = 0x3ffe; // exception types 1..13
bool exceptionTarget(Ctx& x, uint32_t target, bool isTask) {
    return isTask ? task(x, target) : target >= 0x1000 && hasMachSendRight(x.proc, target) && x.proc.findThreadById(target - 0x1000);
}
int32_t validateAction(Ctx& x, uint32_t mask, uint32_t port, uint32_t behavior, int32_t flavor) {
    if (mask & ~kExceptionMask) return 4;
    const auto mode = behavior & ~0x80000000u; // MACH_EXCEPTION_CODES
    if ((mode < 1 || mode > 3) && !(port == 0 && behavior == 0)) return 4;
    if (flavor < 0) return 4;
    if (port && !hasMachSendRight(x.proc, port)) return 15;
    return 0;
}
// Caller holds IPC.mu. A query returns one send-right copy per grouped tuple,
// not one per exception bit. Installed metadata does not add user-name urefs.
int32_t copyActions(Ctx& x, IPC& ipc, uint32_t target, bool isTask, uint32_t mask,
                    GuestPtr masks, GuestPtr count, GuestPtr ports, GuestPtr behaviors, GuestPtr flavors) {
    if (!range(x, count, 4, Memory::kProtRead | Memory::kProtWrite)) return 1;
    const auto capacity = x.mem.read<uint32_t>(count);
    struct Group { uint32_t mask; ExceptionAction action; };
    std::vector<Group> groups;
    auto it = ipc.exceptionActions.find(target);
    ExceptionActions defaults{};
    if (isTask || it != ipc.exceptionActions.end()) {
        const auto& actions = it == ipc.exceptionActions.end() ? defaults : it->second;
        for (unsigned bit = 1; bit < actions.size(); ++bit) if (mask & (1u << bit)) {
            const auto action = actions[bit];
            auto same = std::find_if(groups.begin(), groups.end(), [&](const Group& g) {
                return g.action.port == action.port && g.action.behavior == action.behavior && g.action.flavor == action.flavor;
            });
            if (same != groups.end()) same->mask |= 1u << bit;
            else groups.push_back({1u << bit, action});
        }
    }
    const auto n = std::min(size_t(capacity), groups.size());
    for (auto out : {masks, ports, behaviors, flavors}) if (!range(x, out, n * 4, Memory::kProtWrite)) return 1;
    std::vector<uint32_t> copies;
    for (size_t i = 0; i < n; ++i) if (const auto port = groups[i].action.port; port && port != 0xffffffffu) {
        if (!acquireMachSendRight(x.proc, port)) {
            for (auto prior : copies) modifyMachSendRefs(x.proc, kTaskPort, prior, 0, -1);
            return 19;
        }
        copies.push_back(port);
    }
    for (size_t i = 0; i < n; ++i) {
        const auto& g = groups[i]; const auto offset = uint32_t(i * 4);
        x.mem.write<uint32_t>(masks + offset, g.mask); x.mem.write<uint32_t>(ports + offset, g.action.port);
        x.mem.write<uint32_t>(behaviors + offset, g.action.behavior); x.mem.write<uint32_t>(flavors + offset, g.action.flavor);
    }
    x.mem.write<uint32_t>(count, uint32_t(n));
    return 0;
}
template<bool IsTask>
int32_t getExceptionPorts(Ctx& x, uint32_t target, uint32_t mask, GuestPtr masks, GuestPtr count,
                          GuestPtr ports, GuestPtr behaviors, GuestPtr flavors) {
    if (!exceptionTarget(x, target, IsTask) || (mask & ~kExceptionMask)) return 4;
    auto& ipc = x.proc.service<IPC>(); std::lock_guard lock(ipc.mu);
    return copyActions(x, ipc, target, IsTask, mask, masks, count, ports, behaviors, flavors);
}
void storeActions(IPC& ipc, uint32_t target, uint32_t mask, uint32_t port, uint32_t behavior, int32_t flavor) {
    auto& actions = ipc.exceptionActions[target];
    for (unsigned bit = 1; bit < actions.size(); ++bit) if (mask & (1u << bit)) actions[bit] = {port, behavior, uint32_t(flavor)};
}
template<bool IsTask>
int32_t setExceptionPorts(Ctx& x, uint32_t target, uint32_t mask, uint32_t port, uint32_t behavior, int32_t flavor) {
    if (!exceptionTarget(x, target, IsTask)) return 4;
    if (auto error = validateAction(x, mask, port, behavior, flavor)) return error;
    {
        auto& ipc = x.proc.service<IPC>(); std::lock_guard lock(ipc.mu);
        storeActions(ipc, target, mask, port, behavior, flavor);
    }
    // EXC_BAD_ACCESS (bit 1) is delivered; the other exception types are never raised here.
    if (port && (mask & ~2u)) x.proc.reportDefaulted("Mach exceptions other than EXC_BAD_ACCESS are not raised (handler stored)");
    return 0;
}
template<bool IsTask>
int32_t exceptionPorts(Ctx& x, uint32_t target, uint32_t mask, uint32_t port, uint32_t behavior, int32_t flavor,
                       GuestPtr masks, GuestPtr count, GuestPtr ports, GuestPtr behaviors, GuestPtr flavors) {
    if (!exceptionTarget(x, target, IsTask)) return 4;
    if (auto error = validateAction(x, mask, port, behavior, flavor)) return error;
    {
        auto& ipc = x.proc.service<IPC>(); std::lock_guard lock(ipc.mu);
        if (auto error = copyActions(x, ipc, target, IsTask, mask, masks, count, ports, behaviors, flavors)) return error;
        storeActions(ipc, target, mask, port, behavior, flavor);
    }
    // EXC_BAD_ACCESS (bit 1) is delivered; the other exception types are never raised here.
    if (port && (mask & ~2u)) x.proc.reportDefaulted("Mach exceptions other than EXC_BAD_ACCESS are not raised (handler stored)");
    return 0;
}

// ---- Mach exception delivery ----------------------------------------------------------------
// The kernel's side of exc.defs / mach_exc.defs (32-bit ARM). When a guest thread faults and its
// thread or task has a handler for the exception, the kernel sends a MIG request to the handler's
// port and suspends the thread until the reply: KERN_SUCCESS resumes it (from the state the reply
// or thread_set_state left), anything else falls back to the BSD signal. Runtimes use this for
// faults they expect: Adobe AIR's lazily initialised tables are PROT_NONE pages filled by its
// exception thread on first touch.
// Message layouts: xnu osfmk/mach/exc.defs, mach_exc.defs (request ids 2401-2403, 2405-2407;
// replies +100), 32-bit mach_msg_header_t (24 bytes), mach_msg_port_descriptor_t (12 bytes),
// NDR_record_t (8 bytes, little-endian integers), ARM_THREAD_STATE (flavor 1, 17 words: r0-r12,
// sp, lr, pc, cpsr), ARM_VFP_STATE (2, 65 words), ARM_EXCEPTION_STATE (3: exception, fsr, far).
constexpr uint32_t kMachMsgComplex = 0x80000000u, kPortDispositionSend = 17, kSendOnce = 18;
void putWord(std::vector<uint8_t>& m, uint32_t v) {
    const size_t at = m.size();
    m.resize(at + 4);
    std::memcpy(m.data() + at, &v, 4);
}
void putCode(std::vector<uint8_t>& m, uint32_t v, bool wide) {
    putWord(m, v);
    if (wide) putWord(m, 0);   // mach_exception_data_type_t is 64-bit; codes here are unsigned
}
void putPortDescriptor(std::vector<uint8_t>& m, uint32_t name) {
    putWord(m, name);
    putWord(m, 0);                                // pad1
    putWord(m, kPortDispositionSend << 16);       // pad2:16, disposition:8 (PORT_SEND), type:8 (PORT_DESCRIPTOR)
}
// Writes the thread state the handler asked for; returns its word count.
uint32_t putState(std::vector<uint8_t>& m, const CPU::Cpu& c, uint32_t flavor, uint32_t exception, uint32_t far, bool write) {
    if (flavor == 1) {   // ARM_THREAD_STATE
        for (int i = 0; i < 15; ++i) putWord(m, c.r[i]);
        putWord(m, c.r[CPU::kPC]);
        putWord(m, c.cpsr() | (c.thumb ? 0x20u : 0u));
        return 17;
    }
    if (flavor == 2) {   // ARM_VFP_STATE: d0-d31 as 64 words, fpscr
        uint32_t words[64];
        std::memcpy(words, c.d, sizeof words);
        for (uint32_t w : words) putWord(m, w);
        putWord(m, c.fpscr);
        return 65;
    }
    if (flavor == 3) {   // ARM_EXCEPTION_STATE
        putWord(m, exception);
        putWord(m, write ? 0x80Fu : 0x0Fu);   // FSR: permission fault, page; WnR for writes
        putWord(m, far);
        return 3;
    }
    return 0;
}
std::vector<uint8_t> exceptionRequest(const CPU::Cpu& c, uint32_t behavior, uint32_t flavor, uint32_t threadPort,
                                      uint32_t exception, uint32_t code0, uint32_t code1, bool write, uint32_t& id) {
    const bool wide = (behavior & 0x80000000u) != 0;      // MACH_EXCEPTION_CODES
    const uint32_t mode = behavior & ~0x80000000u;        // 1 default, 2 state, 3 state + identity
    id = (wide ? 2405u : 2401u) + (mode - 1);
    const bool identity = mode != 2;
    std::vector<uint8_t> m(24, 0);                         // header, filled below
    if (identity) {
        putWord(m, 2);                                     // msgh_body.msgh_descriptor_count
        putPortDescriptor(m, threadPort);
        putPortDescriptor(m, kTaskPort);
    }
    putWord(m, 0); putWord(m, 1);                          // NDR_record: int_rep (byte 4) = little-endian
    putWord(m, exception);
    putWord(m, 2);                                         // codeCnt
    putCode(m, code0, wide);
    putCode(m, code1, wide);
    if (mode != 1) {
        putWord(m, flavor);
        const size_t cntAt = m.size();
        putWord(m, 0);
        const uint32_t n = putState(m, c, flavor, exception, code1, write);
        std::memcpy(m.data() + cntAt, &n, 4);
    }
    return m;
}
// Applies a state reply (exception_raise_state[_identity]) to the faulting thread.
void applyState(CPU::Cpu& c, const std::vector<uint8_t>& reply) {
    if (reply.size() < 44) return;
    uint32_t flavor, count;
    std::memcpy(&flavor, reply.data() + 36, 4);
    std::memcpy(&count, reply.data() + 40, 4);
    if (flavor != 1 || count < 17 || reply.size() < 44 + 17 * 4) return;
    uint32_t s[17];
    std::memcpy(s, reply.data() + 44, sizeof s);
    for (int i = 0; i < 16; ++i) c.r[i] = s[i];
    c.setApsrFlags(s[16]);
    c.thumb = ((s[16] >> 5) & 1) | (c.r[CPU::kPC] & 1);
    c.r[CPU::kPC] &= ~1u;
}

// Clock services (Terraria #547): host_get_clock_service(host, id, &clock) then
// clock_get_time(clock, &mach_timespec{unsigned sec; int nsec}). SYSTEM_CLOCK (0) counts from
// boot like mach_absolute_time; CALENDAR_CLOCK (1) is the wall clock the guest sees.
constexpr uint32_t kClockPortBase = 0x00C10000u;
int32_t hostGetClockService(Ctx& x, uint32_t, int32_t id, GuestPtr out) {
    if (id != 0 && id != 1 && id != 2) return 4;                   // KERN_INVALID_ARGUMENT
    if (!range(x, out, 4, Memory::kProtWrite)) return 1;
    x.mem.write<uint32_t>(out, kClockPortBase + uint32_t(id == 2 ? 0 : id));   // REALTIME_CLOCK == SYSTEM
    return 0;
}
int32_t clockGetTime(Ctx& x, uint32_t clock, GuestPtr out) {
    if (clock != kClockPortBase && clock != kClockPortBase + 1) return 4;
    if (!range(x, out, 8, Memory::kProtWrite)) return 1;
    int64_t ns;
    if (clock == kClockPortBase + 1) ns = x.proc.wallNowNs();
    else ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    x.mem.write<uint32_t>(out, uint32_t(ns / 1000000000));
    x.mem.write<int32_t>(out + 4, int32_t(ns % 1000000000));
    return 0;
}
int32_t clockGetRes(Ctx& x, uint32_t clock, int32_t, GuestPtr out, GuestPtr count) {
    if (clock != kClockPortBase && clock != kClockPortBase + 1) return 4;
    if (!range(x, out, 4, Memory::kProtWrite) || !range(x, count, 4, Memory::kProtWrite)) return 1;
    x.mem.write<int32_t>(out, clock == kClockPortBase ? 1 : 1000);   // ns: nanosecond uptime, microsecond calendar
    x.mem.write<uint32_t>(count, 1);
    return 0;
}
int32_t map(Ctx& x, uint32_t owner, GuestPtr out, uint32_t size, uint32_t mask, uint32_t flags,
            uint32_t object, uint64_t, bool, uint32_t current, uint32_t maximum, uint32_t) {
    if (!task(x, owner)) return 16;
    if (!range(x, out, 4, Memory::kProtWrite)) return 1;
    if (!size || size > 0xfffff000 || (current | maximum) & ~7u || (current & ~maximum)) return 4;
    if (object || flags != 1 || !current || maximum != 7) return 46; // Anonymous, anywhere; no maximum-protection tracking.
    const uint64_t alignment = uint64_t(mask) + 1;
    if ((alignment & (alignment - 1)) || alignment > 0x40000000) return 4;
    const uint32_t rounded = (size + 4095) & ~4095u;
    const auto address = x.proc.heap().allocAligned(rounded, std::max(uint32_t(alignment), 4096u));
    if (!address) return 3;
    x.mem.protect(address, rounded, uint8_t(current));
    x.mem.write<uint32_t>(out, address); return 0;
}
int32_t protect(Ctx& x, uint32_t owner, uint32_t address, uint32_t size, bool maximum, uint32_t protection) {
    if (!task(x, owner)) return 16;
    if (protection & ~7u) return 4;
    // GuestArena has no maximum-protection metadata; VM_PROT_NONE makes guard pages.
    if (maximum) return 46;
    if (!size) return 0;
    const uint64_t end = uint64_t(address) + size;
    if (end > (1ull << 32)) return 1;
    for (uint64_t page = address & ~4095u; page < end; page += 4096)
        if (!x.mem.isMapped(uint32_t(page))) return 1;   // KERN_INVALID_ADDRESS
    x.mem.protect(address, size, uint8_t(protection)); return 0;
}
}
void registerStartupMach(Process& p) {
    p.def<&allocate>("_mach_port_allocate");
    p.def<&insert>("_mach_port_insert_right");
    supportDef<&destroy>(p, "_mach_port_destroy", SupportStatus::Approx, "Destroys local receive endpoints and marks installed handler metadata dead; no host kernel ports");
    p.def<&message>("_mach_msg");
    supportDef<&exceptionPorts<true>>(p, "_task_swap_exception_ports", SupportStatus::Approx, "Stores exception handlers; EXC_BAD_ACCESS faults are delivered to them in the kernel's message format, other exception types are not raised");
    supportDef<&exceptionPorts<false>>(p, "_thread_swap_exception_ports", SupportStatus::Approx, "Stores exception handlers; EXC_BAD_ACCESS faults are delivered to them in the kernel's message format, other exception types are not raised");
    supportDef<&setExceptionPorts<true>>(p, "_task_set_exception_ports", SupportStatus::Approx, "Stores exception handlers; EXC_BAD_ACCESS faults are delivered to them in the kernel's message format, other exception types are not raised");
    supportDef<&setExceptionPorts<false>>(p, "_thread_set_exception_ports", SupportStatus::Approx, "Stores exception handlers; EXC_BAD_ACCESS faults are delivered to them in the kernel's message format, other exception types are not raised");
    supportDef<&getExceptionPorts<true>>(p, "_task_get_exception_ports", SupportStatus::Approx, "Returns grouped exception handlers and send-right copies; no host exception ports");
    supportDef<&getExceptionPorts<false>>(p, "_thread_get_exception_ports", SupportStatus::Approx, "Returns grouped exception handlers and send-right copies; no host exception ports");
    p.def<&hostGetClockService>("_host_get_clock_service");
    p.def<&clockGetTime>("_clock_get_time");
    supportDef<&clockGetRes>(p, "_clock_get_attributes", SupportStatus::Real,
                             "the clocks' fixed resolutions: 1 ns uptime, 1 us calendar");
    p.def<&map>("_vm_map");
    p.def<&protect>("_vm_protect");
}

bool deliverMachException(Process& p, CPU::Cpu& c, uint32_t exception, uint32_t code0, uint32_t code1, bool write) {
    if (exception == 0 || exception >= 14) return false;
    GuestThread* t = &p.currentThread();
    // A fault while this thread is already waiting on its handler (or the handler thread
    // faulting on the same thing) is not delivered again: the kernel would deadlock there.
    thread_local int depth = 0;
    thread_local uint32_t lastPc = 0, lastAddr = 0, repeats = 0;
    if (depth > 0) return false;
    const uint32_t pc = c.r[CPU::kPC];
    if (pc == lastPc && code1 == lastAddr) { if (++repeats > 8) return false; }   // the handler isn't fixing it
    else { lastPc = pc; lastAddr = code1; repeats = 0; }
    const uint32_t threadPort = t->id + 0x1000;
    auto& ipc = p.service<IPC>();
    std::unique_lock lock(ipc.mu);
    ExceptionAction action{};
    for (uint32_t target : {threadPort, kTaskPort}) {
        auto it = ipc.exceptionActions.find(target);
        if (it == ipc.exceptionActions.end()) continue;
        const auto& a = it->second[exception];
        if (a.port && a.port != 0xffffffffu) { action = a; break; }
    }
    if (!action.port) return false;
    auto dest = ipc.receive.find(action.port);
    if (dest == ipc.receive.end() || dest->second.size() >= 64) return false;
    const uint32_t mode = action.behavior & ~0x80000000u;
    if (mode < 1 || mode > 3) return false;
    uint32_t id = 0;
    std::vector<uint8_t> msg = exceptionRequest(c, action.behavior, action.flavor, threadPort, exception, code0, code1, write, id);
    const uint32_t reply = ipc.next++;
    ipc.receive.emplace(reply, std::deque<std::vector<uint8_t>>{});
    ipc.replyPorts.insert(reply);
    // Header as the receiver sees it after mach_msg's swap: remote = the send-once reply right,
    // local = the handler's port (written by the receive path).
    const uint32_t bits = (kSendOnce << 8) | (mode != 2 ? kMachMsgComplex : 0u), size = uint32_t(msg.size());
    std::memcpy(msg.data() + 0, &bits, 4);
    std::memcpy(msg.data() + 4, &size, 4);
    std::memcpy(msg.data() + 8, &action.port, 4);
    std::memcpy(msg.data() + 12, &reply, 4);
    std::memcpy(msg.data() + 20, &id, 4);
    dest->second.push_back(std::move(msg));
    ipc.cv.notify_all();
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 4)
        p.logf(LogLevel::Info, "Mach exception %u (code %u, address 0x%08x, pc 0x%08x) sent to the app's handler port 0x%x (behavior 0x%x, flavor %u)",
               exception, code0, code1, pc, action.port, action.behavior, action.flavor);
    p.perf().faultsToApp++;
    std::vector<uint8_t> answer;
    ++depth;
    for (;;) {
        auto it = ipc.receive.find(reply);
        if (it == ipc.receive.end()) break;
        if (!it->second.empty()) { answer = std::move(it->second.front()); break; }
        if (p.stopping()) break;
        ipc.cv.wait_for(lock, std::chrono::milliseconds(10));
    }
    --depth;
    ipc.receive.erase(reply);
    ipc.replyPorts.erase(reply);
    if (answer.size() < 36) return false;
    uint32_t replyId; int32_t retCode;
    std::memcpy(&replyId, answer.data() + 20, 4);
    std::memcpy(&retCode, answer.data() + 32, 4);
    if (replyId != id + 100 || retCode != 0) return false;   // not handled: the BSD signal comes next
    if (mode != 1) applyState(c, answer);
    c.exit = CPU::Exit::None;
    c.exit_info = 0;
    return true;
}
}
