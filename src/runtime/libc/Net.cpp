#include "runtime/compat/Profiles.hpp"
#include "runtime/Rest.hpp"
// HydrogenVM — BSD sockets, name resolution and network interfaces.
//
// By default HydrogenVM runs apps offline (reachability reports no network), so
// the socket layer behaves like a device with networking down: sockets can't
// be created, names don't resolve, and the only interface is lo0. Address
// conversion helpers (inet_*) are real, and select()/poll() work on the file
// descriptors that do exist (files, pipes) and as sleeps.
// An explicit ProcessConfig capability permits outbound IPv4 TCP on loopback.
// No external DNS, external connects or listeners are enabled by it.
//
// IPv4 UDP is always available, but only inside the device: a phone with no
// network still has lo0, and games run their local multiplayer server over it
// (Minecraft PE's RakNet). Sockets are bound to 127.0.0.1 whatever address the
// app asks for, broadcasts go to 127.0.0.1, and any other destination fails
// with ENETUNREACH, so nothing can leave the machine.
#include "runtime/Process.hpp"
#include "Network.hpp"
#include "DarwinErrno.hpp"
#include "runtime/Support.hpp"
#include "TlsBridge.hpp"
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <algorithm>
#include <atomic>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <optional>
#include <sys/ioctl.h>
#include <tuple>
#include <thread>
#include <unistd.h>
#include <vector>

namespace Hydrogen::Runtime {
namespace {

void setErrno(Ctx& x, int e) { x.mem.write<uint32_t>(x.proc.currentThread().errnoAddr, uint32_t(e)); }
constexpr int kEBADF = 9, kEINVAL = 22, kENETDOWN = 50, kEAFNOSUPPORT = 47, kENOSPC = 28, kEMFILE = 24, kENXIO = 6, kEADDRNOTAVAIL = 49;
constexpr int kAF_UNIX = 1, kAF_INET = 2, kAF_INET6 = 30, kAF_LINK = 18;

int32_t failWith(Ctx& x, int e) { setErrno(x, e); return -1; }

struct AddrInfoState {
    explicit AddrInfoState(Process&) {}
    std::mutex mu;
    std::map<uint32_t, std::vector<uint32_t>> allocations;
};
// Explicit local TCP capability; never resolves or connects to external hosts.
struct SocketState {
    explicit SocketState(Process& p) { p.onExit([this] { clear(); }); }
    std::mutex mu;
    std::set<int> fds;
    std::set<int> udp;   // subset of fds: loopback-only datagram sockets
    void clear() { std::lock_guard lock(mu); for (int fd : fds) { ::shutdown(fd, SHUT_RDWR); ::close(fd); } fds.clear(); udp.clear(); }
    ~SocketState() { clear(); }
};
bool owns(Ctx& x, int fd) { return isNetworkSocket(x.proc, fd); }
int32_t pollHost(Ctx&, std::vector<pollfd>&, int32_t);
bool waitSocket(Ctx& x, int fd, short events) {
    std::vector<pollfd> fds{{fd, events, 0}};
    int r = pollHost(x, fds, -1);
    if (r < 0) return false;
    if (r == 0) { setErrno(x, 4); return false; } // interrupted by process stop
    if (fds[0].revents & POLLNVAL) { setErrno(x, kEBADF); return false; }
    return true;
}
int32_t hostFailure(Ctx& x) { return failWith(x, darwinErrno(errno)); }
bool span(Ctx& x, GuestPtr ptr, uint32_t n, uint8_t prot) {
    if (!n) return true;
    uint64_t end = uint64_t(ptr) + n;
    if (!ptr || end > (uint64_t(1) << 32)) return false;
    for (uint64_t a = ptr; a < end; a = (a & ~uint64_t(4095)) + 4096)
        if ((x.mem.protAt(uint32_t(a)) & prot) != prot) return false;
    return true;
}
bool internet(Ctx& x) { return Compat::internetAccess(x.proc); }
void tellInternetOnce(Ctx& x) {
    static std::atomic<bool> told{false};
    if (!told.exchange(true)) x.proc.logf(LogLevel::Info, "Internet: allowed for this game (its \"Allow internet\" switch is on)");
}
// Which name each address came from, so a bridged secure connection can name its server.
struct HostNameState {
    explicit HostNameState(Process&) {}
    std::mutex mu;
    std::map<uint32_t, std::string> byIp;
};
void rememberName(Ctx& x, uint32_t ipNetworkOrder, const std::string& name) {
    if (name.empty()) return;
    auto& s = x.proc.service<HostNameState>();
    std::lock_guard lock(s.mu);
    s.byIp[ipNetworkOrder] = name;
}
std::string nameFor(Ctx& x, uint32_t ipNetworkOrder) {
    auto& s = x.proc.service<HostNameState>();
    { std::lock_guard lock(s.mu); auto it = s.byIp.find(ipNetworkOrder); if (it != s.byIp.end()) return it->second; }
    char b[INET_ADDRSTRLEN] = ""; in_addr a{}; a.s_addr = ipNetworkOrder;
    inet_ntop(AF_INET, &a, b, sizeof b);
    return b;
}
// The bridge's workers outlive a guest call and may outlive the process: they log through
// this sink, which the process clears as it goes away.
struct BridgeLogSink { std::mutex mu; Process* proc = nullptr; };
struct BridgeLogState {
    explicit BridgeLogState(Process& p) : sink(std::make_shared<BridgeLogSink>()) { sink->proc = &p; }
    ~BridgeLogState() { std::lock_guard lock(sink->mu); sink->proc = nullptr; }
    std::shared_ptr<BridgeLogSink> sink;
};
// ---- kqueue / kevent (Darwin's event queue; asio's reactor runs on it), over poll.
// Each queue is a host descriptor (so close works) plus a table of registrations. Read and
// write filters report what poll reports; EV_CLEAR (edge-triggered) is kept by reporting a
// registration again only after something changed: the descriptor was read from or written to
// (any send/recv/read/write on it bumps its generation) or, for reads, the byte count changed.
struct KqueueState {
    explicit KqueueState(Process&) {}
    struct Reg { int16_t filter; uint16_t flags; uint32_t fflags; uint32_t udata; bool enabled; bool triggered;
                 uint64_t seenGen; int64_t seenAvail; bool reported; };
    struct Queue { std::map<std::pair<uint32_t, int16_t>, Reg> regs; };
    std::mutex mu;
    std::map<int, Queue> queues;
    std::map<int, uint64_t> ioGen;   // fd -> I/O generation
};
void bumpIoGen(Process& p, int fd) {
    auto& k = p.service<KqueueState>();
    std::lock_guard lock(k.mu);
    if (!k.queues.empty()) ++k.ioGen[fd];
}
// Plain (unencrypted) web traffic of a game allowed online gets the same play-log lines as a
// bridged connection: what was asked, what came back, how it ended.
struct PlainHttpState {
    explicit PlainHttpState(Process&) {}
    std::mutex mu;
    std::map<int, std::unique_ptr<HttpLog>> byFd;
};
void plainHttpChunk(Process& p, int fd, bool fromGame, const void* data, size_t n) {
    auto& s = p.service<PlainHttpState>();
    std::lock_guard lock(s.mu);
    auto it = s.byFd.find(fd);
    if (it != s.byFd.end() && n) it->second->chunk(fromGame, static_cast<const char*>(data), n);
}
bool isUdp(Ctx& x, int fd) { auto& s = x.proc.service<SocketState>(); std::lock_guard lock(s.mu); return s.udp.count(fd) != 0; }
int32_t n_socket(Ctx& x, int32_t family, int32_t type, int32_t protocol) {
    if (family == kAF_INET && type == SOCK_DGRAM && (protocol == 0 || protocol == IPPROTO_UDP)) {
        int fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) return hostFailure(x);
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        auto& state = x.proc.service<SocketState>();
        std::lock_guard lock(state.mu); state.fds.insert(fd); state.udp.insert(fd);
        return fd;
    }
    if (!x.proc.config().loopbackNetwork && !internet(x)) return failWith(x, kENETDOWN);
    if (family != kAF_INET) return failWith(x, kEAFNOSUPPORT);
    if (type != SOCK_STREAM || (protocol != 0 && protocol != IPPROTO_TCP)) return failWith(x, 43);
    int fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return hostFailure(x);
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    int one = 1;
    if (::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one) < 0) { int e = errno; ::close(fd); errno = e; return hostFailure(x); }
#endif
    auto& state = x.proc.service<SocketState>();
    std::lock_guard lock(state.mu); state.fds.insert(fd);
    return fd;
}
// Darwin sockaddr_in: len, family, port (network order), address.
bool readSockaddr(Ctx& x, GuestPtr addr, uint32_t len, sockaddr_in& out) {
    if (!addr || len < 8 || !span(x, addr, 8, Memory::kProtRead)) return false;
    out = sockaddr_in{}; out.sin_family = AF_INET;
#ifdef __APPLE__
    out.sin_len = sizeof out;
#endif
    x.mem.copyOut(&out.sin_port, addr + 2, 2); x.mem.copyOut(&out.sin_addr, addr + 4, 4);
    return x.mem.read<uint8_t>(addr + 1) == kAF_INET;
}
void writeSockaddr(Ctx& x, GuestPtr addr, GuestPtr lenp, const sockaddr_in& in) {
    if (!addr || !lenp || !span(x, lenp, 4, Memory::kProtRW)) return;
    uint8_t d[16] = {16, uint8_t(kAF_INET)};
    std::memcpy(d + 2, &in.sin_port, 2); std::memcpy(d + 4, &in.sin_addr, 4);
    const uint32_t cap = x.mem.read<uint32_t>(lenp);
    if (span(x, addr, std::min<uint32_t>(cap, 16), Memory::kProtWrite)) x.mem.copyIn(addr, d, std::min<uint32_t>(cap, 16));
    x.mem.write<uint32_t>(lenp, 16);
}
// Where a datagram may go: loopback as is; broadcasts and "this host" (0.0.0.0)
// to 127.0.0.1. Anything else would leave the device.
bool udpDestination(Ctx& x, sockaddr_in& a) {
    const uint32_t ip = ntohl(a.sin_addr.s_addr);
    if ((ip >> 24) == 127) return true;
    if (internet(x) && ip != 0) return true;   // the player allowed this game online
    if (ip == 0 || ip == 0xFFFFFFFFu || (ip & 0xFF) == 0xFF) { a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); return true; }
    static std::atomic<bool> told{false};
    if (!told.exchange(true)) {
        char b[INET_ADDRSTRLEN] = "";
        inet_ntop(AF_INET, &a.sin_addr, b, sizeof b);
        x.proc.logf(LogLevel::Info, "UDP to %s refused: only the device's own loopback is reachable offline", b);
    }
    return false;
}
int32_t n_bind(Ctx& x, int32_t fd, GuestPtr addr, uint32_t len) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    if (!isUdp(x, fd)) return failWith(x, 45);
    sockaddr_in a{};
    if (!readSockaddr(x, addr, len, a)) return failWith(x, kEINVAL);
    // Never listen beyond the device; a game allowed online may still send from any address.
    a.sin_addr.s_addr = htonl(internet(x) && a.sin_addr.s_addr == 0 ? INADDR_ANY : INADDR_LOOPBACK);
    return ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0 ? hostFailure(x) : 0;
}
int32_t n_getsockname(Ctx& x, int32_t fd, GuestPtr addr, GuestPtr lenp) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    sockaddr_in a{}; socklen_t n = sizeof a;
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &n) < 0) return hostFailure(x);
    writeSockaddr(x, addr, lenp, a);
    return 0;
}
int32_t n_getpeername(Ctx& x, int32_t fd, GuestPtr addr, GuestPtr lenp) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    sockaddr_in a{}; socklen_t n = sizeof a;
    if (::getpeername(fd, reinterpret_cast<sockaddr*>(&a), &n) < 0) return hostFailure(x);
    writeSockaddr(x, addr, lenp, a);
    return 0;
}
int32_t n_send(Ctx& x, int32_t fd, GuestPtr buf, uint32_t n, uint32_t flags);
int32_t n_sendto(Ctx& x, int32_t fd, GuestPtr buf, uint32_t n, uint32_t flags, GuestPtr addr, uint32_t alen) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    if (!addr) return n_send(x, fd, buf, n, flags);
    if (!isUdp(x, fd)) return failWith(x, 56);   // EISCONN: a TCP socket ignores the address
    sockaddr_in a{};
    if (!readSockaddr(x, addr, alen, a)) return failWith(x, kEINVAL);
    if (!udpDestination(x, a)) return failWith(x, 51);
    if (n > 65507 || !span(x, buf, n, Memory::kProtRead)) return failWith(x, n > 65507 ? 40 : 14);   // EMSGSIZE / EFAULT
    int hostFlags = 0;
#ifdef MSG_NOSIGNAL
    hostFlags |= MSG_NOSIGNAL;
#endif
    const ssize_t out = ::sendto(fd, x.mem.host(buf), n, hostFlags, reinterpret_cast<sockaddr*>(&a), sizeof a);
    return out < 0 ? hostFailure(x) : int32_t(out);
}
int32_t n_recvfrom(Ctx& x, int32_t fd, GuestPtr buf, uint32_t n, uint32_t flags, GuestPtr addr, GuestPtr lenp) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    if ((flags & ~(2u | 128u)) != 0) return failWith(x, 45);   // MSG_PEEK, MSG_DONTWAIT
    if (n > INT32_MAX || !span(x, buf, n, Memory::kProtWrite)) return failWith(x, 14);
    const bool nonblocking = (flags & 128) || (::fcntl(fd, F_GETFL) & O_NONBLOCK);
    const int hostFlags = (flags & 2) ? MSG_PEEK : 0;
    for (;;) {
        sockaddr_in a{}; socklen_t alen = sizeof a;
        const ssize_t got = ::recvfrom(fd, x.mem.host(buf), n, hostFlags | MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&a), &alen);
        if (got >= 0) { writeSockaddr(x, addr, lenp, a); return int32_t(got); }
        if (errno != EAGAIN || nonblocking) return hostFailure(x);
        if (!waitSocket(x, fd, POLLIN)) return -1;
    }
}
int32_t n_connect(Ctx& x, int32_t fd, GuestPtr addr, uint32_t len) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    if (len < 16 || !span(x, addr, 16, Memory::kProtRead)) return failWith(x, kEINVAL);
    if (x.mem.read<uint8_t>(addr + 1) != kAF_INET) return failWith(x, kEAFNOSUPPORT);
    sockaddr_in host{}; host.sin_family = AF_INET;
#ifdef __APPLE__
    host.sin_len = sizeof host;
#endif
    x.mem.copyOut(&host.sin_port, addr + 2, 2); x.mem.copyOut(&host.sin_addr, addr + 4, 4);
    // Preserve main's UDP destination policy separately from the local TCP
    // transport and its explicit port overrides.
    if (isUdp(x, fd)) {
        if (!udpDestination(x, host)) return failWith(x, 51);
        return ::connect(fd, reinterpret_cast<sockaddr*>(&host), sizeof host) < 0 ? hostFailure(x) : 0;
    }
    char ipBuf[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET, &host.sin_addr, ipBuf, sizeof(ipBuf));
    uint16_t origPort = ntohs(host.sin_port);
    x.proc.logf(LogLevel::Debug, "guest connect fd=%d to %s:%d", fd, ipBuf, origPort);
    if (internet(x) && origPort == 443 && x.proc.config().tlsBridge) {
        // A secure connection: the game's own TLS is likely too old for today's servers, so it
        // talks to a local bridge that speaks modern TLS to the server (TlsBridge.hpp).
        tellInternetOnce(x);
        const std::string server = nameFor(x, host.sin_addr.s_addr);
        auto sink = x.proc.service<BridgeLogState>().sink;
        const uint16_t local = x.proc.config().tlsBridge->open(server, host.sin_addr.s_addr, origPort,
            [sink](const std::string& line) { std::lock_guard lock(sink->mu); if (sink->proc) sink->proc->log(LogLevel::Info, line); });
        if (!local) return failWith(x, 61);   // ECONNREFUSED
        x.proc.logf(LogLevel::Info, "Internet: secure connection to %s (%s:%d) goes through the TLS bridge", server.c_str(), ipBuf, origPort);
        host.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        host.sin_port = htons(local);
    } else if ((ntohl(host.sin_addr.s_addr) >> 24) != 127 && internet(x)) {
        tellInternetOnce(x);
        const std::string server = nameFor(x, host.sin_addr.s_addr);
        x.proc.logf(LogLevel::Info, "Internet: connecting to %s (%s:%d)", server.c_str(), ipBuf, origPort);
        auto sink = x.proc.service<BridgeLogState>().sink;
        auto& plain = x.proc.service<PlainHttpState>();
        std::lock_guard lock(plain.mu);
        plain.byFd[fd] = std::make_unique<HttpLog>(server + ":" + std::to_string(origPort),
            [sink](const std::string& line) { std::lock_guard l(sink->mu); if (sink->proc) sink->proc->log(LogLevel::Info, line); });
    } else if ((ntohl(host.sin_addr.s_addr) >> 24) != 127) {
        x.proc.logf(LogLevel::Warning, "connect rejected: non-loopback %s:%d", ipBuf, origPort);
        return failWith(x, 51);
    }
    if(host.sin_addr.s_addr==htonl(INADDR_LOOPBACK)) {
        auto mapped=x.proc.config().loopbackPortOverrides.find(ntohs(host.sin_port));
        if(mapped!=x.proc.config().loopbackPortOverrides.end()) {
            x.proc.logf(LogLevel::Debug, "port override %d -> %d", origPort, mapped->second);
            host.sin_port=htons(mapped->second);
        }
    }
    int flags = ::fcntl(fd, F_GETFL);
    if (flags < 0) return hostFailure(x);
    bool blocking = !(flags & O_NONBLOCK);
    if (blocking && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return hostFailure(x);
    int r = ::connect(fd, reinterpret_cast<sockaddr*>(&host), sizeof host), saved = errno;
    if (blocking && r < 0 && saved == EINPROGRESS) {
        if (!waitSocket(x, fd, POLLOUT)) { ::fcntl(fd, F_SETFL, flags); return -1; }
        socklen_t size = sizeof saved;
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &saved, &size) < 0) saved = errno;
        r = saved ? -1 : 0;
    }
    if (blocking) ::fcntl(fd, F_SETFL, flags);
    x.proc.logf(LogLevel::Debug, "guest connect fd=%d finished r=%d saved_errno=%d", fd, r, saved);
    errno = saved;
    return r < 0 ? hostFailure(x) : 0;
}
int hostMsgFlags(uint32_t flags, bool receive) {
    uint32_t allowed = receive ? (1u | 2u | 64u | 128u) : (1u | 4u | 128u | 0x80000u);
    if (flags & ~allowed) return -1;
    int out = flags & 1 ? MSG_OOB : 0;
    if (receive && (flags & 2)) out |= MSG_PEEK;
    if (receive && (flags & 64)) out |= MSG_WAITALL;
    if (!receive && (flags & 4)) out |= MSG_DONTROUTE;
    if (flags & 128) out |= MSG_DONTWAIT;
#ifdef MSG_NOSIGNAL
    if (!receive) out |= MSG_NOSIGNAL;
#endif
    return out;
}
int32_t n_send(Ctx& x, int32_t fd, GuestPtr buf, uint32_t n, uint32_t flags) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    x.proc.logf(LogLevel::Debug, "guest send fd=%d n=%u flags=%u", fd, n, flags);
    int hostFlags = hostMsgFlags(flags, false);
    if (hostFlags < 0) return failWith(x, 45);
    if (n > INT32_MAX || !span(x, buf, n, Memory::kProtRead)) return failWith(x, 14);
    bool nonblocking = (flags & 128) || (::fcntl(fd, F_GETFL) & O_NONBLOCK);
    for (;;) {
        ssize_t out = ::send(fd, x.mem.host(buf), n, hostFlags | MSG_DONTWAIT);
        if (out >= 0) { plainHttpChunk(x.proc, fd, true, x.mem.host(buf), size_t(out)); bumpIoGen(x.proc, fd); return int32_t(out); }
        if (errno != EAGAIN || nonblocking) return hostFailure(x);
        if (!waitSocket(x, fd, POLLOUT)) return -1;
    }
}
int32_t n_recv(Ctx& x, int32_t fd, GuestPtr buf, uint32_t n, uint32_t flags) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    int hostFlags = hostMsgFlags(flags, true);
    if (hostFlags < 0) return failWith(x, 45);
    if (n > INT32_MAX || !span(x, buf, n, Memory::kProtWrite)) return failWith(x, 14);
    if ((flags & 66) == 66) return failWith(x, 45); // WAITALL + PEEK not implemented
    bool nonblocking = (flags & 128) || (::fcntl(fd, F_GETFL) & O_NONBLOCK);
    uint32_t received = 0;
    for (;;) {
        ssize_t out = ::recv(fd, x.mem.host(buf + received), n - received, hostFlags | MSG_DONTWAIT);
        bumpIoGen(x.proc, fd);
        if (out >= 0) {
            if (out > 0 && !(hostFlags & MSG_PEEK)) plainHttpChunk(x.proc, fd, false, x.mem.host(buf + received), size_t(out));
            received += uint32_t(out);
            if (!out || received == n || nonblocking || !(flags & 64)) return int32_t(received);
        } else if (errno != EAGAIN || nonblocking) return received ? int32_t(received) : hostFailure(x);
        if (!waitSocket(x, fd, POLLIN)) return received ? int32_t(received) : -1;
    }
}
int32_t n_shutdown(Ctx& x, int32_t fd, int32_t how) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    if (how < 0 || how > 2) return failWith(x, kEINVAL);
    return ::shutdown(fd, how) < 0 ? hostFailure(x) : 0;
}
int32_t n_setsockopt(Ctx& x, int32_t fd, int32_t level, int32_t opt, GuestPtr value, uint32_t len) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    if (len != 4 || !span(x, value, 4, Memory::kProtRead)) return failWith(x, kEINVAL);
    int v = x.mem.read<int32_t>(value), hostLevel = SOL_SOCKET, hostOpt;
    if (level == 0 && isUdp(x, fd)) {
        // IPPROTO_IP. Offline the datagram stays on loopback, where TTL, TOS and multicast change nothing.
        if (!internet(x)) return 0;
        // Online they matter: apply TTL (Darwin 4) and TOS (3); anything else is not supported.
        if (opt != 3 && opt != 4) return failWith(x, 42);
        return ::setsockopt(fd, IPPROTO_IP, opt == 4 ? IP_TTL : IP_TOS, &v, sizeof v) < 0 ? hostFailure(x) : 0;
    }
    if (level == 6 && opt == 1) { hostLevel = IPPROTO_TCP; hostOpt = TCP_NODELAY; }
    else if (level == 0xffff && opt == 0x20) hostOpt = SO_BROADCAST;
    else if (level == 0xffff && opt == 0x200) {
#ifdef SO_REUSEPORT
        hostOpt = SO_REUSEPORT;
#else
        return 0;
#endif
    }
    else if (level != 0xffff) return failWith(x, 42);
    else if (opt == 4) hostOpt = SO_REUSEADDR;
    else if (opt == 8) hostOpt = SO_KEEPALIVE;
    else if (opt == 0x1001) hostOpt = SO_SNDBUF;
    else if (opt == 0x1002) hostOpt = SO_RCVBUF;
    else if (opt == 0x1022 && v == 1) {
        // macOS sets SO_NOSIGPIPE on creation; Linux applies MSG_NOSIGNAL to
        // every send (including write through System.cpp) for owned sockets.
        return 0;
    } else return failWith(x, 42);
    return ::setsockopt(fd, hostLevel, hostOpt, &v, sizeof v) < 0 ? hostFailure(x) : 0;
}
int32_t n_getsockopt(Ctx& x, int32_t fd, int32_t level, int32_t opt, GuestPtr value, GuestPtr len) {
    if (!owns(x, fd)) return failWith(x, kEBADF);
    if (!span(x, len, 4, Memory::kProtRW) || x.mem.read<uint32_t>(len) < 4 || !span(x, value, 4, Memory::kProtWrite)) return failWith(x, kEINVAL);
    int v = 0, hostOpt;
    if (level != 0xffff) return failWith(x, 42);
    if (opt == 0x1007) hostOpt = SO_ERROR;
    else if (opt == 0x1008) hostOpt = SO_TYPE;
    else if (opt == 0x1001) hostOpt = SO_SNDBUF;
    else if (opt == 0x1002) hostOpt = SO_RCVBUF;
    else return failWith(x, 42);
    socklen_t size = sizeof v;
    if (::getsockopt(fd, SOL_SOCKET, hostOpt, &v, &size) < 0) return hostFailure(x);
    if (hostOpt == SO_ERROR) v = darwinErrno(v);
    x.mem.write<int32_t>(value, v); x.mem.write<uint32_t>(len, 4); return 0;
}
// Darwin addrinfo (32 bytes): flags, family, socktype, protocol, addrlen, canonname, addr, next.
// The real resolver, IPv4 only, for a game the player allowed online.
int32_t internetAddrInfo(Ctx& x, GuestPtr node, GuestPtr service, GuestPtr hints, GuestPtr res) {
    addrinfo h{}; h.ai_family = AF_INET;
    if (hints) {
        if (!span(x, hints, 32, Memory::kProtRead)) return 3;
        const uint32_t flags = x.mem.read<uint32_t>(hints);
        const int family = x.mem.read<int32_t>(hints + 4);
        if (family && family != kAF_INET) return 5;   // EAI_FAMILY: no IPv6 sockets here
        h.ai_socktype = x.mem.read<int32_t>(hints + 8);
        h.ai_protocol = x.mem.read<int32_t>(hints + 12);
        if (h.ai_socktype && h.ai_socktype != SOCK_STREAM && h.ai_socktype != SOCK_DGRAM) return 10;
        if (flags & 1) h.ai_flags |= AI_PASSIVE;
        if (flags & 2) h.ai_flags |= AI_CANONNAME;
        if (flags & 4) h.ai_flags |= AI_NUMERICHOST;
        if (flags & 0x1000) h.ai_flags |= AI_NUMERICSERV;
    }
    const std::string name = node ? x.proc.readCString(node, 256) : "";
    const std::string serv = service ? x.proc.readCString(service, 64) : "";
    if (name.empty() && serv.empty()) return 8;
    tellInternetOnce(x);
    addrinfo* found = nullptr;
    const int r = ::getaddrinfo(name.empty() ? nullptr : name.c_str(), serv.empty() ? nullptr : serv.c_str(), &h, &found);
    if (r != 0) {
        x.proc.logf(LogLevel::Info, "Internet: could not resolve %s (%s)", name.c_str(), gai_strerror(r));
        // Darwin EAI_*: 2 AGAIN, 4 FAIL, 8 NONAME, 9 SERVICE, 10 SOCKTYPE.
        return r == EAI_AGAIN ? 2 : r == EAI_SERVICE ? 9 : r == EAI_SOCKTYPE ? 10 : r == EAI_FAIL ? 4 : 8;
    }
    auto& heap = x.proc.heap();
    std::vector<uint32_t> owned;
    uint32_t head = 0, prev = 0;
    for (addrinfo* a = found; a; a = a->ai_next) {
        if (a->ai_family != AF_INET || !a->ai_addr) continue;
        const auto* in = reinterpret_cast<const sockaddr_in*>(a->ai_addr);
        const int type = a->ai_socktype ? a->ai_socktype : SOCK_STREAM;
        const uint32_t node32 = heap.allocZeroed(32), addr = heap.allocZeroed(16);
        owned.push_back(node32); owned.push_back(addr);
        x.mem.write<uint32_t>(node32 + 4, kAF_INET); x.mem.write<uint32_t>(node32 + 8, uint32_t(type));
        x.mem.write<uint32_t>(node32 + 12, a->ai_protocol ? uint32_t(a->ai_protocol) : uint32_t(type == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP));
        x.mem.write<uint32_t>(node32 + 16, 16); x.mem.write<uint32_t>(node32 + 24, addr);
        if (!head && a->ai_canonname) { const uint32_t c = x.proc.allocCString(a->ai_canonname); owned.push_back(c); x.mem.write<uint32_t>(node32 + 20, c); }
        x.mem.write<uint8_t>(addr, 16); x.mem.write<uint8_t>(addr + 1, kAF_INET);
        x.mem.write<uint16_t>(addr + 2, in->sin_port); x.mem.write<uint32_t>(addr + 4, in->sin_addr.s_addr);
        rememberName(x, in->sin_addr.s_addr, name);
        if (prev) x.mem.write<uint32_t>(prev + 28, node32); else head = node32;
        prev = node32;
    }
    ::freeaddrinfo(found);
    if (!head) return 8;
    auto& state = x.proc.service<AddrInfoState>();
    { std::lock_guard lock(state.mu); state.allocations[head] = std::move(owned); }
    x.mem.write<uint32_t>(res, head);
    return 0;
}
// Darwin addrinfo layout differs from the host (including sockaddr length byte).
int32_t n_getaddrinfo(Ctx& x, GuestPtr node, GuestPtr service, GuestPtr hints, GuestPtr res) {
    if (!span(x, res, 4, Memory::kProtWrite)) return 8;
    x.mem.write<uint32_t>(res, 0);
    if (!x.proc.config().loopbackNetwork && !internet(x)) return 8;
    std::string name = node ? x.proc.readCString(node, 256) : "";
    const bool aliasName = std::find(x.proc.config().loopbackAliases.begin(), x.proc.config().loopbackAliases.end(), name) != x.proc.config().loopbackAliases.end();
    if (internet(x) && !aliasName) return internetAddrInfo(x, node, service, hints, res);
    x.proc.logf(LogLevel::Debug, "getaddrinfo node=%s", name.c_str());
    in_addr ip{};
    bool alias = std::find(x.proc.config().loopbackAliases.begin(), x.proc.config().loopbackAliases.end(), name) != x.proc.config().loopbackAliases.end();
    if (name == "localhost" || alias) { ip.s_addr = htonl(INADDR_LOOPBACK); if (alias) rememberName(x, ip.s_addr, name); }
    else if (inet_pton(AF_INET, name.c_str(), &ip) != 1 || (ntohl(ip.s_addr) >> 24) != 127) {
        x.proc.logf(LogLevel::Info, "Loopback resolver refused host: %s", name.c_str()); return 8;
    }
    uint32_t flags = 0;
    if (hints) {
        if (!span(x, hints, 32, Memory::kProtRead)) return 3;
        flags = x.mem.read<uint32_t>(hints);
        int family = x.mem.read<int32_t>(hints + 4), type = x.mem.read<int32_t>(hints + 8), protocol = x.mem.read<int32_t>(hints + 12);
        if (family && family != kAF_INET) return 5;
        if ((type && type != SOCK_STREAM) || (protocol && protocol != IPPROTO_TCP)) return 10;
        if (flags & ~uint32_t(2 | 4 | 0x1000)) return 3; // CANONNAME / NUMERICHOST / NUMERICSERV
        if ((flags & 4) && (name == "localhost" || alias)) return 8;
    }
    uint32_t port = 0;
    if (service) {
        std::string s = x.proc.readCString(service, 16);
        if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) return 9;
        for (char c : s) { port = port * 10 + unsigned(c - '0'); if (port > 65535) return 9; }
    }
    auto& heap = x.proc.heap();
    uint32_t result = heap.allocZeroed(32), addr = heap.allocZeroed(16);
    x.mem.write<uint32_t>(result + 4, kAF_INET); x.mem.write<uint32_t>(result + 8, SOCK_STREAM);
    x.mem.write<uint32_t>(result + 12, IPPROTO_TCP); x.mem.write<uint32_t>(result + 16, 16); x.mem.write<uint32_t>(result + 24, addr);
    if (flags & 2) x.mem.write<uint32_t>(result + 20, x.proc.allocCString(name));
    x.mem.write<uint8_t>(addr, 16); x.mem.write<uint8_t>(addr + 1, kAF_INET);
    x.mem.write<uint16_t>(addr + 2, htons(uint16_t(port))); x.mem.write<uint32_t>(addr + 4, ip.s_addr);
    auto& state = x.proc.service<AddrInfoState>();
    { std::lock_guard lock(state.mu); state.allocations[result] = {addr, x.mem.read<uint32_t>(result + 20), result}; }
    x.mem.write<uint32_t>(res, result); return 0;
}
// The other way round: an address in letters. Nobody is asked, so it is always the number, but for this device.
int32_t n_getnameinfo(Ctx& x, GuestPtr addr, uint32_t length, GuestPtr node, uint32_t nodeSize, GuestPtr service, uint32_t serviceSize, int32_t flags) {
    enum { kNumericHost = 2, kNameRequired = 4, kBadFlags = 3, kFamily = 5, kNoName = 8, kOverflow = 14 };   // Darwin's
    if (flags & ~0x1f) return kBadFlags;
    sockaddr_in a{};
    if (!readSockaddr(x, addr, length, a)) return kFamily;
    if (!node) nodeSize = 0;
    if (!service) serviceSize = 0;
    if (!nodeSize && !serviceSize) return kNoName;
    const bool here = a.sin_addr.s_addr == htonl(INADDR_LOOPBACK);
    if ((flags & kNameRequired) && ((flags & kNumericHost) || !here)) return kNoName;
    char text[INET_ADDRSTRLEN] = {};
    ::inet_ntop(AF_INET, &a.sin_addr, text, sizeof text);
    const std::string host = here && !(flags & kNumericHost) ? "localhost" : text, port = std::to_string(ntohs(a.sin_port));
    if ((nodeSize && (host.size() >= nodeSize || !span(x, node, uint32_t(host.size() + 1), Memory::kProtWrite))) ||
        (serviceSize && (port.size() >= serviceSize || !span(x, service, uint32_t(port.size() + 1), Memory::kProtWrite)))) return kOverflow;
    if (nodeSize) x.mem.copyIn(node, host.c_str(), host.size() + 1);
    if (serviceSize) x.mem.copyIn(service, port.c_str(), port.size() + 1);
    return 0;
}
void n_freeaddrinfo(Ctx& x, GuestPtr addr) {
    // Only allocations produced by this implementation are accepted below.
    if (!addr) return;
    auto& state = x.proc.service<AddrInfoState>();
    std::lock_guard lock(state.mu);
    auto it = state.allocations.find(addr);
    if (it == state.allocations.end()) return;
    for (uint32_t ptr : it->second) if (ptr) x.proc.heap().free(ptr);
    state.allocations.erase(it);
}
int32_t n_unsupportedSocket(Ctx& x, int32_t fd) { return failWith(x, owns(x, fd) ? 45 : kEBADF); }
int32_t n_socketpair(Ctx& x, int32_t domain, int32_t type, int32_t protocol, GuestPtr sv) {
    if (domain != kAF_UNIX) return failWith(x, kEAFNOSUPPORT);
    int cleanType = type & ~0x80000000u;
    if (cleanType != SOCK_STREAM && cleanType != SOCK_DGRAM) return failWith(x, 43);
    if (!span(x, sv, 8, Memory::kProtWrite)) return failWith(x, 14);
    int fds[2]{-1, -1};
    if (::socketpair(AF_UNIX, cleanType, protocol, fds) < 0) return hostFailure(x);
    ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    int one = 1;
    ::setsockopt(fds[0], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    ::setsockopt(fds[1], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    auto& state = x.proc.service<SocketState>();
    {
        std::lock_guard lock(state.mu);
        state.fds.insert(fds[0]);
        state.fds.insert(fds[1]);
    }
    x.mem.write<int32_t>(sv, fds[0]);
    x.mem.write<int32_t>(sv + 4, fds[1]);
    x.proc.logf(LogLevel::Debug, "guest socketpair -> %d, %d", fds[0], fds[1]);
    return 0;
}
int32_t n_zero(Ctx&) { return 0; }
uint32_t n_gaiStrerror(Ctx& x, int32_t e) {
    static const char sKey = 0; uint32_t& s = x.proc.processSlot(&sKey);
    if (!s) s = x.proc.allocCString("nodename nor servname provided, or not known");
    (void)e;
    return s;
}
uint32_t n_nullHost(Ctx&, GuestPtr) { return 0; }
// gethostbyname for a game the player allowed online. Darwin hostent (20 bytes): name,
// aliases, addrtype, length, addr_list. Like the real one it returns static storage that
// the next call overwrites; numeric and loopback names resolve without the network.
struct HostentState {
    explicit HostentState(Process&) {}
    std::mutex mu;
    uint32_t block = 0;
};
uint32_t n_gethostbyname(Ctx& x, GuestPtr namePtr) {
    if (!namePtr) return 0;
    const std::string name = x.proc.readCString(namePtr, 256);
    std::vector<uint32_t> ips;
    in_addr ip{};
    if (name == "localhost") ips.push_back(htonl(INADDR_LOOPBACK));
    else if (inet_pton(AF_INET, name.c_str(), &ip) == 1) ips.push_back(ip.s_addr);
    else if (internet(x)) {
        tellInternetOnce(x);
        addrinfo h{}, *found = nullptr; h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM;
        if (::getaddrinfo(name.c_str(), nullptr, &h, &found) == 0) {
            for (addrinfo* a = found; a && ips.size() < 8; a = a->ai_next)
                if (a->ai_family == AF_INET && a->ai_addr) {
                    ips.push_back(reinterpret_cast<const sockaddr_in*>(a->ai_addr)->sin_addr.s_addr);
                    rememberName(x, ips.back(), name);
                }
            ::freeaddrinfo(found);
        } else x.proc.logf(LogLevel::Info, "Internet: could not resolve %s", name.c_str());
    }
    if (ips.empty()) return 0;
    // Layout in one block: hostent 20, aliases {0} 4, addr_list 9 x 4, addresses 8 x 4, name 256.
    auto& st = x.proc.service<HostentState>();
    std::lock_guard lock(st.mu);
    if (!st.block) st.block = x.proc.heap().allocZeroed(20 + 4 + 36 + 32 + 256);
    const uint32_t b = st.block, aliases = b + 20, list = aliases + 4, addrs = list + 36, nm = addrs + 32;
    x.mem.copyIn(nm, name.c_str(), std::min<size_t>(name.size(), 255)); x.mem.write<uint8_t>(nm + std::min<size_t>(name.size(), 255), 0);
    x.mem.write<uint32_t>(b, nm); x.mem.write<uint32_t>(b + 4, aliases);
    x.mem.write<uint32_t>(b + 8, kAF_INET); x.mem.write<uint32_t>(b + 12, 4); x.mem.write<uint32_t>(b + 16, list);
    x.mem.write<uint32_t>(aliases, 0);
    for (size_t i = 0; i < 9; ++i) x.mem.write<uint32_t>(list + uint32_t(i) * 4, i < ips.size() ? addrs + uint32_t(i) * 4 : 0);
    for (size_t i = 0; i < ips.size(); ++i) x.mem.write<uint32_t>(addrs + uint32_t(i) * 4, ips[i]);
    return b;
}
uint32_t n_nullHost3(Ctx&, GuestPtr, uint32_t, int32_t) { return 0; }
// Interfaces a phone has: lo0 and en0 (Wi-Fi). Apps read en0's MAC address
// through sysctl(NET_RT_IFLIST) (System.cpp) and fail when en0 is missing.
// link_ntoa(const struct sockaddr_dl*) (Goat Simulator #536): BSD's text form of a link-level
// address, "name:a.b.c..." with each byte in hex without a leading zero, in a static buffer.
// struct sockaddr_dl: len, family, index(2), type, nlen, alen, slen, data[12] (name then address).
uint32_t n_linkNtoa(Ctx& x, GuestPtr sdl) {
    static const char kBuf = 0;
    uint32_t& buf = x.proc.processSlot(&kBuf);
    if (!buf) buf = x.proc.allocStatic(64);
    static const char hex[] = "0123456789abcdef";
    std::string out;
    if (sdl) {
        const uint8_t nlen = x.mem.read<uint8_t>(sdl + 5), alen = x.mem.read<uint8_t>(sdl + 6);
        for (uint32_t i = 0; i < nlen && out.size() < 40; ++i) out += char(x.mem.read<uint8_t>(sdl + 8 + i));
        if (nlen && alen) out += ':';
        for (uint32_t i = 0; i < alen && out.size() < 60; ++i) {
            if (i) out += '.';
            const uint8_t b = x.mem.read<uint8_t>(sdl + 8 + nlen + i);
            if (b > 0xf) out += hex[b >> 4];
            out += hex[b & 0xf];
        }
    }
    out.resize(std::min<size_t>(out.size(), 63));
    for (size_t i = 0; i < out.size(); ++i) x.mem.write<uint8_t>(buf + uint32_t(i), uint8_t(out[i]));
    x.mem.write<uint8_t>(buf + uint32_t(out.size()), 0);
    return buf;
}
uint32_t n_ifNameToIndex(Ctx& x, GuestPtr name) {
    if (!name) return 0;
    const std::string n = x.proc.readCString(name);
    return n == "lo0" ? 1 : n == "en0" ? 2 : 0;
}

uint32_t n_ifIndexToName(Ctx& x, uint32_t index, GuestPtr out) {
    const char* const name = index == 1 ? "lo0" : index == 2 ? "en0" : nullptr;
    if (!name) { setErrno(x, 6); return 0; }   // ENXIO
    x.mem.copyIn(out, name, 4);
    return out;
}

// ---- inet_*
uint32_t n_inetAddr(Ctx& x, GuestPtr s) {
    in_addr a{};
    return inet_aton(x.proc.readCString(s).c_str(), &a) ? a.s_addr : 0xFFFFFFFFu;
}
int32_t n_inetAton(Ctx& x, GuestPtr s, GuestPtr out) {
    in_addr a{};
    if (!inet_aton(x.proc.readCString(s).c_str(), &a)) return 0;
    if (out) x.mem.write<uint32_t>(out, a.s_addr);
    return 1;
}
uint32_t n_inetNtoa(Ctx& x, uint32_t addr) {
    static const char bufKey = 0; uint32_t& buf = x.proc.threadSlot(&bufKey);
    if (!buf) buf = x.proc.heap().alloc(16);
    in_addr a{};
    a.s_addr = addr;
    const char* s = inet_ntoa(a);
    x.mem.copyIn(buf, s, std::strlen(s) + 1);
    return buf;
}
// ether_ntoa: Darwin prints each byte in hex without zero padding ("2:0:0:0:0:0").
uint32_t n_etherNtoa(Ctx& x, GuestPtr mac) {
    static const char bufKey = 0; uint32_t& buf = x.proc.threadSlot(&bufKey);
    if (!buf) buf = x.proc.heap().alloc(20);
    uint8_t b[6] = {};
    if (mac) x.mem.copyOut(b, mac, 6);
    char s[20];
    std::snprintf(s, sizeof s, "%x:%x:%x:%x:%x:%x", b[0], b[1], b[2], b[3], b[4], b[5]);
    x.mem.copyIn(buf, s, std::strlen(s) + 1);
    return buf;
}
int32_t n_inetPton(Ctx& x, int32_t af, GuestPtr src, GuestPtr dst) {
    const std::string s = x.proc.readCString(src);
    if (af == kAF_INET) { in_addr a{}; if (inet_pton(AF_INET, s.c_str(), &a) != 1) return 0; x.mem.copyIn(dst, &a, 4); return 1; }
    if (af == kAF_INET6) { in6_addr a{}; if (inet_pton(AF_INET6, s.c_str(), &a) != 1) return 0; x.mem.copyIn(dst, &a, 16); return 1; }
    return failWith(x, kEAFNOSUPPORT);
}
uint32_t n_inetNtop(Ctx& x, int32_t af, GuestPtr src, GuestPtr dst, uint32_t size) {
    char buf[64];
    const char* r = nullptr;
    if (af == kAF_INET) r = inet_ntop(AF_INET, x.mem.host(src), buf, sizeof buf);
    else if (af == kAF_INET6) r = inet_ntop(AF_INET6, x.mem.host(src), buf, sizeof buf);
    else { failWith(x, kEAFNOSUPPORT); return 0; }
    if (!r || std::strlen(buf) + 1 > size) { failWith(x, kENOSPC); return 0; }
    x.mem.copyIn(dst, buf, std::strlen(buf) + 1);
    return dst;
}

// ---- getifaddrs: the interfaces a phone lists. lo0 (AF_LINK + 127.0.0.1) and en0, the Wi-Fi
// interface: its AF_LINK entry carries the MAC address iOS 7+ gives apps (02:00:00:00:00:00),
// the same one sysctl(NET_RT_IFLIST) reports. Games read it as a device id and crash on nil
// when en0 is missing (Groove Coaster Zero). en0 gets an IPv4 address (a home Wi-Fi one) only
// when the player allowed the game online; offline, it is a Wi-Fi interface that is not joined.
// struct ifaddrs { next, name, flags, addr, netmask, dstaddr, data } (28 bytes); every node
// owns its name and addresses.
int32_t n_getifaddrs(Ctx& x, GuestPtr out) {
    auto& h = x.proc.heap();
    auto sockIn = [&](uint32_t ip) {
        const uint32_t a = h.alloc(16);
        for (uint32_t i = 0; i < 16; i += 4) x.mem.write<uint32_t>(a + i, 0);
        x.mem.write<uint8_t>(a, 16);
        x.mem.write<uint8_t>(a + 1, kAF_INET);
        x.mem.write<uint32_t>(a + 4, htonl(ip));
        return a;
    };
    // sockaddr_dl { len, family, index(2), type, nlen, alen, slen, data[12] }
    auto link = [&](uint16_t index, const char* name, bool ether) {
        const uint32_t dl = h.alloc(20);
        for (uint32_t i = 0; i < 20; i += 4) x.mem.write<uint32_t>(dl + i, 0);
        x.mem.write<uint8_t>(dl, 20);
        x.mem.write<uint8_t>(dl + 1, kAF_LINK);
        x.mem.write<uint16_t>(dl + 2, index);
        x.mem.write<uint8_t>(dl + 4, ether ? 6 : 24);   // IFT_ETHER / IFT_LOOP
        x.mem.write<uint8_t>(dl + 5, 3);
        x.mem.write<uint8_t>(dl + 6, ether ? 6 : 0);    // sdl_alen
        x.mem.copyIn(dl + 8, name, 3);
        if (ether) x.mem.write<uint8_t>(dl + 11, 0x02); // 02:00:00:00:00:00
        return dl;
    };
    auto node = [&](uint32_t next, const char* name, uint32_t flags, uint32_t addr, uint32_t mask, uint32_t dst) {
        const uint32_t nm = h.alloc(4);
        x.mem.copyIn(nm, name, 4);
        const uint32_t n = h.alloc(28);
        const uint32_t v[7] = {next, nm, flags, addr, mask, dst, 0};
        for (uint32_t i = 0; i < 7; ++i) x.mem.write<uint32_t>(n + i * 4, v[i]);
        return n;
    };
    const uint32_t loFlags = 0x1 | 0x8 | 0x40 | 0x8000;            // UP | LOOPBACK | RUNNING | MULTICAST
    const uint32_t enFlags = 0x1 | 0x2 | 0x40 | 0x800 | 0x8000;    // UP | BROADCAST | RUNNING | SIMPLEX | MULTICAST
    uint32_t list = 0;
    if (internet(x)) list = node(list, "en0", enFlags, sockIn(0xC0A80102), sockIn(0xFFFFFF00), sockIn(0xC0A801FF));
    list = node(list, "en0", enFlags, link(2, "en0", true), 0, 0);
    list = node(list, "lo0", loFlags, sockIn(0x7F000001), sockIn(0xFF000000), 0);
    list = node(list, "lo0", loFlags, link(1, "lo0", false), 0, 0);
    x.mem.write<uint32_t>(out, list);
    return 0;
}
void n_freeifaddrs(Ctx& x, GuestPtr p) {
    auto& h = x.proc.heap();
    while (p) {
        const uint32_t next = x.mem.read<uint32_t>(p);
        for (uint32_t off : {4u, 12u, 16u, 20u}) if (uint32_t a = x.mem.read<uint32_t>(p + off)) h.free(a);
        h.free(p);
        p = next;
    }
}

// ---- select / poll over host fds (files, pipes); with nothing to watch they sleep.
void sleepFor(Ctx& x, int64_t us) {
    const auto end = GuestClock::now() + std::chrono::microseconds(us);
    while (!x.proc.stopping() && GuestClock::now() < end)
        restFor(GuestClock::until(end, std::chrono::milliseconds(50)));
}
int32_t pollHost(Ctx& x, std::vector<pollfd>& fds, int32_t timeoutMs) {
    std::optional<BlockedScope> blocked;
    if (timeoutMs != 0) blocked.emplace(x.proc, fds.size() == 1 ? "a socket wait (poll/recv/send/accept/connect)" : "poll/select/kevent on sockets",
                                        fds.empty() ? 0u : uint32_t(fds[0].fd));
    if (fds.empty()) {
        if (timeoutMs < 0) { while (!x.proc.stopping()) restFor(std::chrono::milliseconds(50)); return 0; }
        sleepFor(x, int64_t(timeoutMs) * 1000);
        return 0;
    }
    // Poll in slices so a stopping app isn't stuck here.
    const auto end = GuestClock::now() + std::chrono::milliseconds(timeoutMs < 0 ? 0 : timeoutMs);
    for (;;) {
        int slice = 50;
        if (timeoutMs >= 0) slice = int(std::chrono::duration_cast<std::chrono::milliseconds>(GuestClock::until(end, std::chrono::milliseconds(50))).count());
        const int r = resting([&] { return ::poll(fds.data(), nfds_t(fds.size()), slice); });
        if (r != 0) return r < 0 ? failWith(x, errno == EBADF ? kEBADF : kEINVAL) : r;
        if (x.proc.stopping() || (timeoutMs >= 0 && GuestClock::now() >= end)) return 0;
    }
}
constexpr int16_t kEvfiltRead = -1, kEvfiltWrite = -2, kEvfiltUser = -10;
constexpr uint16_t kEvAdd = 0x1, kEvDelete = 0x2, kEvEnable = 0x4, kEvDisable = 0x8, kEvOneshot = 0x10, kEvClear = 0x20,
                   kEvError = 0x4000, kEvEof = 0x8000;
constexpr uint32_t kNoteTrigger = 0x01000000;
int32_t n_kqueue(Ctx& x) {
    const int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);   // a descriptor number that close() releases
    if (fd < 0) return hostFailure(x);
    auto& k = x.proc.service<KqueueState>();
    std::lock_guard lock(k.mu);
    k.queues[fd] = {};
    return fd;
}
// struct kevent (32-bit): ident 4, filter 2, flags 2, fflags 4, data 4, udata 4 = 20 bytes.
int32_t n_kevent(Ctx& x, int32_t kq, GuestPtr changes, int32_t nchanges, GuestPtr events, int32_t nevents, GuestPtr timeout) {
    auto& k = x.proc.service<KqueueState>();
    int32_t timeoutMs = -1;
    if (timeout) {
        const int64_t sec = int32_t(x.mem.read<uint32_t>(timeout)), nsec = int32_t(x.mem.read<uint32_t>(timeout + 4));
        timeoutMs = int32_t(std::clamp<int64_t>(sec * 1000 + (nsec + 999999) / 1000000, 0, INT32_MAX));
    }
    using Out = std::tuple<uint32_t, int16_t, uint16_t, uint32_t, int32_t, uint32_t>;   // ident, filter, flags, fflags, data, udata
    std::vector<Out> out;
    {
        std::lock_guard lock(k.mu);
        auto q = k.queues.find(kq);
        if (q == k.queues.end()) return failWith(x, kEBADF);
        for (int32_t i = 0; i < nchanges; ++i) {
            const GuestPtr c = changes + uint32_t(i) * 20;
            const uint32_t ident = x.mem.read<uint32_t>(c);
            const int16_t filter = int16_t(x.mem.read<uint16_t>(c + 4));
            const uint16_t flags = x.mem.read<uint16_t>(c + 6);
            const uint32_t fflags = x.mem.read<uint32_t>(c + 8), udata = x.mem.read<uint32_t>(c + 16);
            const auto key = std::make_pair(ident, filter);
            auto it = q->second.regs.find(key);
            if (flags & kEvDelete) { if (it != q->second.regs.end()) q->second.regs.erase(it); continue; }
            if (flags & kEvAdd) {
                KqueueState::Reg r{filter, flags, fflags, udata, true, false, ~0ull, -1, false};
                if (it != q->second.regs.end()) r.triggered = it->second.triggered;
                it = q->second.regs.insert_or_assign(key, r).first;
            }
            if (it == q->second.regs.end()) continue;
            if (flags & kEvEnable) it->second.enabled = true;
            if (flags & kEvDisable) it->second.enabled = false;
            if (filter == kEvfiltUser && (fflags & kNoteTrigger)) it->second.triggered = true;
            it->second.udata = udata;
        }
    }
    if (nevents <= 0) return 0;
    std::optional<BlockedScope> blocked;
    if (timeoutMs != 0) blocked.emplace(x.proc, "kevent (waiting for socket or user events)", uint32_t(kq));
    const auto deadline = GuestClock::now() + std::chrono::milliseconds(timeoutMs < 0 ? 0 : timeoutMs);
    for (;;) {
        std::vector<pollfd> fds;
        std::vector<std::pair<uint32_t, int16_t>> keys;
        {
            std::lock_guard lock(k.mu);
            auto q = k.queues.find(kq);
            if (q == k.queues.end()) return failWith(x, kEBADF);
            for (auto& [key, r] : q->second.regs) {
                if (!r.enabled) continue;
                if (r.filter == kEvfiltUser) {
                    if (r.triggered && out.size() < size_t(nevents)) {
                        out.emplace_back(key.first, r.filter, uint16_t(r.flags & (kEvClear | kEvOneshot)), 0, 0, r.udata);
                        if (r.flags & kEvClear) r.triggered = false;
                    }
                    continue;
                }
                if (r.filter != kEvfiltRead && r.filter != kEvfiltWrite) continue;
                fds.push_back(pollfd{int(key.first), short(r.filter == kEvfiltRead ? POLLIN : POLLOUT), 0});
                keys.push_back(key);
            }
        }
        if (!fds.empty() && ::poll(fds.data(), nfds_t(fds.size()), 0) < 0 && errno != EINTR) return hostFailure(x);
        {
            std::lock_guard lock(k.mu);
            auto q = k.queues.find(kq);
            if (q == k.queues.end()) return failWith(x, kEBADF);
            for (size_t i = 0; i < fds.size() && out.size() < size_t(nevents); ++i) {
                auto it = q->second.regs.find(keys[i]);
                if (it == q->second.regs.end()) continue;
                KqueueState::Reg& r = it->second;
                if (!fds[i].revents) { r.reported = false; continue; }
                const int fd = int(keys[i].first);
                int avail = 0;
                if (r.filter == kEvfiltRead) ::ioctl(fd, FIONREAD, &avail);
                const uint64_t gen = k.ioGen[fd];
                const bool eof = fds[i].revents & (POLLHUP | POLLERR | POLLNVAL);
                if ((r.flags & kEvClear) && r.reported && gen == r.seenGen && (r.filter != kEvfiltRead || avail == r.seenAvail)) continue;
                r.reported = true; r.seenGen = gen; r.seenAvail = avail;
                uint16_t f = uint16_t(r.flags & (kEvClear | kEvOneshot));
                if (eof) f |= kEvEof;
                if (fds[i].revents & POLLNVAL) f |= kEvError;
                out.emplace_back(keys[i].first, r.filter, f, 0, r.filter == kEvfiltRead ? avail : 0, r.udata);
                if (r.flags & kEvOneshot) q->second.regs.erase(it);
            }
        }
        if (!out.empty() || timeoutMs == 0 || (timeoutMs > 0 && GuestClock::now() >= deadline) || x.proc.stopping()) break;
        // Nothing to report yet: wait until a descriptor changes, in short slices so user
        // events from other threads and EV_CLEAR re-arms (after I/O) are seen promptly.
        int32_t slice = 10;
        if (timeoutMs > 0)
            slice = int32_t(std::chrono::duration_cast<std::chrono::milliseconds>(GuestClock::until(deadline, std::chrono::milliseconds(slice))).count());
        bool anyClearReported = false;
        {
            std::lock_guard lock(k.mu);
            auto q = k.queues.find(kq);
            if (q != k.queues.end()) for (auto& [key, r] : q->second.regs) anyClearReported |= r.reported;
        }
        if (fds.empty() || anyClearReported) restFor(std::chrono::milliseconds(slice));   // the phone's, as below
        else resting([&] { return ::poll(fds.data(), nfds_t(fds.size()), slice); });
    }
    const size_t n = std::min(out.size(), size_t(nevents));
    for (size_t i = 0; i < n; ++i) {
        const GuestPtr e = events + uint32_t(i) * 20;
        const auto& [ident, filter, flags, fflags, data, udata] = out[i];
        x.mem.write<uint32_t>(e, ident); x.mem.write<uint16_t>(e + 4, uint16_t(filter)); x.mem.write<uint16_t>(e + 6, flags);
        x.mem.write<uint32_t>(e + 8, fflags); x.mem.write<uint32_t>(e + 12, uint32_t(data)); x.mem.write<uint32_t>(e + 16, udata);
    }
    return int32_t(n);
}
constexpr short kPollMask = POLLIN | POLLPRI | POLLOUT | POLLERR | POLLHUP | POLLNVAL;
int32_t n_poll(Ctx& x, GuestPtr fds, uint32_t n, int32_t timeout) {
    std::vector<pollfd> h(n);
    for (uint32_t i = 0; i < n; ++i) {
        h[i].fd = int32_t(x.mem.read<uint32_t>(fds + i * 8));
        const uint16_t ev = x.mem.read<uint16_t>(fds + i * 8 + 4);
        h[i].events = short((ev & kPollMask) | ((ev & 0x40) ? POLLIN : 0));   // POLLRDNORM
        h[i].revents = 0;
    }
    const int32_t r = pollHost(x, h, timeout);
    for (uint32_t i = 0; i < n; ++i) x.mem.write<uint16_t>(fds + i * 8 + 6, uint16_t(h[i].revents & kPollMask));
    return r;
}
// select(nfds, readfds, writefds, errorfds, timeval*): Darwin fd_set is 1024 bits in 32-bit words.
int32_t n_select(Ctx& x, int32_t nfds, GuestPtr rs, GuestPtr ws, GuestPtr es, GuestPtr tv) {
    int32_t timeoutMs = -1;
    if (tv) timeoutMs = int32_t(x.mem.read<uint32_t>(tv)) * 1000 + int32_t(x.mem.read<uint32_t>(tv + 4)) / 1000;
    auto isSet = [&](GuestPtr set, int fd) { return set && (x.mem.read<uint32_t>(set + uint32_t(fd / 32) * 4) >> (fd % 32) & 1); };
    std::vector<pollfd> h;
    std::vector<int> which;
    nfds = std::min(nfds, 1024);
    for (int fd = 0; fd < nfds; ++fd) {
        short ev = 0;
        if (isSet(rs, fd)) ev |= POLLIN;
        if (isSet(ws, fd)) ev |= POLLOUT;
        if (isSet(es, fd)) ev |= POLLPRI;
        if (ev) h.push_back(pollfd{fd, ev, 0});
    }
    const int32_t r = pollHost(x, h, timeoutMs);
    if (r < 0) return r;
    for (auto& fd : h) if (fd.revents & POLLNVAL) return failWith(x, kEBADF);
    auto clear = [&](GuestPtr set) { if (set) for (int w = 0; w < (nfds + 31) / 32; ++w) x.mem.write<uint32_t>(set + uint32_t(w) * 4, 0); };
    clear(rs); clear(ws); clear(es);
    int32_t count = 0;
    auto mark = [&](GuestPtr set, int fd) {
        if (!set) return;
        const uint32_t a = set + uint32_t(fd / 32) * 4;
        x.mem.write<uint32_t>(a, x.mem.read<uint32_t>(a) | (1u << (fd % 32)));
        ++count;
    };
    for (auto& p : h) {
        if (p.revents & (POLLIN | POLLHUP | POLLERR)) mark(rs, p.fd);
        if (p.revents & POLLOUT) mark(ws, p.fd);
        if (p.revents & POLLPRI) mark(es, p.fd);
    }
    return count;
}

// ---- pipe / dup2 (host fds pass through)
int32_t n_pipe(Ctx& x, GuestPtr fds) {
    int f[2];
    if (::pipe(f) != 0) return failWith(x, kEMFILE);   // (no pipe2 on iOS)
    ::fcntl(f[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(f[1], F_SETFD, FD_CLOEXEC);
    x.mem.write<uint32_t>(fds, uint32_t(f[0]));
    x.mem.write<uint32_t>(fds + 4, uint32_t(f[1]));
    return 0;
}
int32_t n_dup2(Ctx& x, int32_t from, int32_t to) {
    if (to <= 2) return to;   // stdout/stderr feed the app log; keep them
    const int r = ::dup2(from, to);
    if (r >= 0) duplicateNetworkSocket(x.proc, from, to);
    return r < 0 ? failWith(x, kEBADF) : r;
}

// ---- execinfo
int32_t n_backtrace(Ctx&, GuestPtr, int32_t) { return 0; }
uint32_t n_backtraceSymbols(Ctx& x, GuestPtr, int32_t) { return x.proc.heap().alloc(4); }

} // namespace

bool isNetworkSocket(Process& p, int fd) {
    auto& s = p.service<SocketState>(); std::lock_guard lock(s.mu); return s.fds.count(fd) != 0;
}
bool networkInterfaceIoctl(Ctx& x, unsigned int req, unsigned int arg, int& result) {
    // The interfaces as (name, family, ip, mask) rows; AF_LINK rows carry en0's MAC.
    struct If { const char* name; uint8_t family; uint32_t ip, mask; uint16_t index; };
    std::vector<If> ifs = {{"lo0", kAF_LINK, 0, 0, 1}, {"lo0", kAF_INET, 0x7F000001, 0xFF000000, 1}, {"en0", kAF_LINK, 0, 0, 2}};
    if (internet(x)) ifs.push_back({"en0", kAF_INET, 0xC0A80102, 0xFFFFFF00, 2});
    auto writeSockaddr = [&](uint32_t at, const If& f, uint32_t ip) -> uint32_t {   // returns its length
        if (f.family == kAF_LINK) {
            uint8_t dl[20] = {};
            dl[0] = 20; dl[1] = kAF_LINK; std::memcpy(dl + 2, &f.index, 2);
            const bool ether = f.index == 2;
            dl[4] = ether ? 6 : 24; dl[5] = 3; dl[6] = ether ? 6 : 0;
            std::memcpy(dl + 8, f.name, 3);
            if (ether) dl[11] = 0x02;   // 02:00:00:00:00:00
            x.mem.copyIn(at, dl, sizeof dl);
            return 20;
        }
        uint8_t in[16] = {};
        in[0] = 16; in[1] = kAF_INET;
        const uint32_t be = htonl(ip);
        std::memcpy(in + 4, &be, 4);
        x.mem.copyIn(at, in, sizeof in);
        return 16;
    };
    auto findInet = [&](const std::string& name) -> const If* {
        for (const If& f : ifs) if (name == f.name && f.family == kAF_INET) return &f;
        return nullptr;
    };
    if (!arg) return false;
    switch (req) {
        case 0xC0086924: {   // SIOCGIFCONF: struct ifconf { int len; char* buf; } of ifreq (name[16] + sockaddr)
            const uint32_t room = x.mem.read<uint32_t>(arg), buf = x.mem.read<uint32_t>(arg + 4);
            uint32_t used = 0;
            for (const If& f : ifs) {
                const uint32_t size = 16 + (f.family == kAF_LINK ? 20u : 16u);
                if (!buf || used + size > room) break;
                char name[16] = {};
                std::memcpy(name, f.name, 3);
                x.mem.copyIn(buf + used, name, 16);
                writeSockaddr(buf + used + 16, f, f.ip);
                used += size;
            }
            x.mem.write<uint32_t>(arg, used);
            result = 0;
            return true;
        }
        case 0xC0206911: {   // SIOCGIFFLAGS: struct ifreq { name[16]; short flags; }
            const std::string name = x.proc.readCString(arg);
            if (name != "lo0" && name != "en0") { result = failWith(x, kENXIO); return true; }
            x.mem.write<uint16_t>(arg + 16, uint16_t(name == "lo0" ? 0x8049 : 0x8863));
            result = 0;
            return true;
        }
        case 0xC0206921:     // SIOCGIFADDR
        case 0xC0206925: {   // SIOCGIFNETMASK
            const std::string name = x.proc.readCString(arg);
            const If* f = findInet(name);
            if (!f) { result = failWith(x, name == "en0" ? kEADDRNOTAVAIL : kENXIO); return true; }
            writeSockaddr(arg + 16, *f, req == 0xC0206921 ? f->ip : f->mask);
            result = 0;
            return true;
        }
    }
    return false;
}
int networkRead(Ctx& x, int fd, unsigned int buffer, unsigned int count) {
    if (x.proc.session().replayingDetails() && internet(x)) {
        if (count > INT32_MAX || !span(x, buffer, count, Memory::kProtWrite)) return failWith(x, 14);
        if (auto rec = x.proc.session().replayNetAnswer(count)) {
            if (!rec->empty()) x.mem.copyIn(buffer, rec->data(), rec->size());
            return int(rec->size());
        }
    }
    const int r = n_recv(x, fd, buffer, count, 0);
    if (x.proc.session().recordingDetails() && r > 0 && internet(x)) {
        x.proc.session().recordNetAnswer(x.mem.host(buffer), size_t(r),
                                           x.proc.sessionMs(), x.proc.sessionSwaps(), x.proc.sessionHooks());
    }
    return r;
}
int networkWrite(Ctx& x, int fd, unsigned int buffer, unsigned int count) { return n_send(x, fd, buffer, count, 0); }
int closeNetworkSocket(Process& p, int fd) {
    {
        auto& plain = p.service<PlainHttpState>();
        std::lock_guard lock(plain.mu);
        if (auto it = plain.byFd.find(fd); it != plain.byFd.end()) { it->second->ended("closed by the game"); plain.byFd.erase(it); }
    }
    auto& s = p.service<SocketState>(); std::lock_guard lock(s.mu);
    if (!s.fds.erase(fd)) return -2;
    s.udp.erase(fd);
    return ::close(fd);
}
void duplicateNetworkSocket(Process& p, int from, int to) {
    auto& s = p.service<SocketState>(); std::lock_guard lock(s.mu);
    bool owned = s.fds.count(from) != 0, udp = s.udp.count(from) != 0;
    s.fds.erase(to); s.udp.erase(to);
    if (owned) s.fds.insert(to);
    if (udp) s.udp.insert(to);
}

void registerLibcNet(Process& p) {
    p.def<&n_socket>("_socket");
    p.def<&n_socketpair>("_socketpair");
    p.service<SocketState>();
    p.def<&n_connect>("_connect"); p.def<&n_send>("_send"); p.def<&n_recv>("_recv");
    p.def<&n_shutdown>("_shutdown"); p.def<&n_getsockopt>("_getsockopt"); p.def<&n_setsockopt>("_setsockopt");
    p.def<&n_bind>("_bind"); p.def<&n_sendto>("_sendto"); p.def<&n_recvfrom>("_recvfrom");
    p.def<&n_getsockname>("_getsockname"); p.def<&n_getpeername>("_getpeername");
    for (const char* f : {"_listen", "_accept", "_sendmsg", "_recvmsg", "_sendfile"})
        p.def<&n_unsupportedSocket>(f);
    p.def<&n_getaddrinfo>("_getaddrinfo");
    p.def<&n_freeaddrinfo>("_freeaddrinfo");
    supportDef<&n_getnameinfo>(p, "_getnameinfo", SupportStatus::Approx, "the address and the port as numbers; no name is looked up");
    p.def<&n_gaiStrerror>("_gai_strerror");
    supportDef<&n_gethostbyname>(p, "_gethostbyname", SupportStatus::Real, "IPv4 resolver; names other than numeric/localhost resolve only when the game is allowed online");
    p.def<&n_nullHost3>("_gethostbyaddr");
    p.def<&n_ifNameToIndex>("_if_nametoindex");
    p.def<&n_ifIndexToName>("_if_indextoname");
    p.def<&n_linkNtoa>("_link_ntoa");
    p.def<&n_inetAddr>("_inet_addr");
    p.def<&n_inetAton>("_inet_aton");
    p.def<&n_inetNtoa>("_inet_ntoa");
    p.def<&n_inetPton>("_inet_pton");
    p.def<&n_inetNtop>("_inet_ntop");
    p.def<&n_getifaddrs>("_getifaddrs");
    p.def<&n_etherNtoa>("_ether_ntoa");
    p.def<&n_freeifaddrs>("_freeifaddrs");
    p.def<&n_poll>("_poll");
    supportDef<&n_kqueue>(p, "_kqueue", SupportStatus::Approx, "kqueue over poll: read, write and user filters; EV_CLEAR reports again after I/O on the descriptor");
    supportDef<&n_kevent>(p, "_kevent", SupportStatus::Approx, "kqueue over poll: read, write and user filters; EV_CLEAR reports again after I/O on the descriptor");
    p.def<&n_select>("_select");
    p.def<&n_select>("_select$DARWIN_EXTSN");
    p.def<&n_pipe>("_pipe");
    p.def<&n_dup2>("_dup2");
    p.def<&n_backtrace>("_backtrace");
    p.def<&n_backtraceSymbols>("_backtrace_symbols");
    (void)n_zero;
}

} // namespace Hydrogen::Runtime
