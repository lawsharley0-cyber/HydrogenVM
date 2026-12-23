// HydrogenVM — <stdlib.h>: heap, conversions, sorting, random numbers,
// environment, process exit.
#include <mutex>
#include "runtime/Process.hpp"
#include "runtime/Support.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <random>
#include <fcntl.h>
#include <glob.h>
#include <unistd.h>

namespace Hydrogen::Runtime {

void flushGuestStdio(Process& p);   // Stdio.cpp

namespace {

inline void setErrno(Ctx& x, int e) { x.mem.write<uint32_t>(x.proc.currentThread().errnoAddr, uint32_t(e)); }

// ------------------------------------------------------------------ heap ---

uint32_t m_malloc(Ctx& x, uint32_t n) { const uint32_t a = x.proc.heap().alloc(n); if (!a) setErrno(x, ENOMEM); return a; }
uint32_t m_calloc(Ctx& x, uint32_t n, uint32_t s) {
    const uint64_t total = uint64_t(n) * s;
    if (total > 0x7FFFFFFF) { setErrno(x, ENOMEM); return 0; }
    return x.proc.heap().allocZeroed(uint32_t(total));
}
uint32_t m_realloc(Ctx& x, uint32_t p, uint32_t n) { return x.proc.heap().realloc(p, n); }
uint32_t m_reallocf(Ctx& x, uint32_t p, uint32_t n) { const uint32_t r = x.proc.heap().realloc(p, n); if (!r && n) x.proc.heap().free(p); return r; }
void     m_free(Ctx& x, uint32_t p) { x.proc.heap().free(p); }
uint32_t m_valloc(Ctx& x, uint32_t n) { return x.proc.heap().allocAligned(n, 4096); }
int32_t  m_posix_memalign(Ctx& x, GuestPtr out, uint32_t align, uint32_t n) {
    // sizeof(void*) is four in the ARMv7 guest, regardless of the host ABI.
    if (align < 4 || (align & (align - 1))) return EINVAL;
    const uint32_t a = x.proc.heap().allocAligned(n, align);
    if (!a) return ENOMEM;
    x.mem.write<uint32_t>(out, a);
    return 0;
}
uint32_t m_malloc_size(Ctx& x, uint32_t p) { return x.proc.heap().blockSize(p); }
// sbrk, as Darwin's libc emulates it: one 4 MB region handed out from the bottom. A request that
// does not fit returns -1, and an app's own allocator (PvZ carries dlmalloc) then turns to mmap.
// Zero or a negative size reports the current break; the break never moves down.
struct SbrkRegion {
    explicit SbrkRegion(Process&) {}
    std::mutex mu;
    uint32_t brk = 0, left = 4u << 20;
};
uint32_t m_sbrk(Ctx& x, int32_t size) {
    auto& r = x.proc.service<SbrkRegion>();
    std::lock_guard<std::mutex> lk(r.mu);
    if (!r.brk) {
        r.brk = x.proc.heap().allocZeroed(r.left);
        if (!r.brk) { setErrno(x, ENOMEM); return 0xFFFFFFFFu; }
    }
    if (size <= 0) return r.brk;
    if (uint32_t(size) > r.left) { setErrno(x, ENOMEM); return 0xFFFFFFFFu; }
    r.brk += uint32_t(size);
    r.left -= uint32_t(size);
    return r.brk - uint32_t(size);
}
uint32_t m_brk(Ctx& x, GuestPtr) { setErrno(x, ENOMEM); return 0xFFFFFFFFu; }   // Darwin's brk always fails
uint32_t m_malloc_good_size(Ctx&, uint32_t n) { return (n + 15) & ~15u; }
uint32_t m_zone_size(Ctx& x, uint32_t, uint32_t p) { return x.proc.heap().blockSize(p); }
uint32_t m_zone_malloc(Ctx& x, uint32_t, uint32_t n) { return x.proc.heap().alloc(n); }
uint32_t m_zone_calloc(Ctx& x, uint32_t, uint32_t n, uint32_t s) { return m_calloc(x, n, s); }
uint32_t m_zone_realloc(Ctx& x, uint32_t, uint32_t p, uint32_t n) { return x.proc.heap().realloc(p, n); }
void     m_zone_free(Ctx& x, uint32_t, uint32_t p) { x.proc.heap().free(p); }
void     m_zone_free_definite(Ctx& x, uint32_t, uint32_t p, uint32_t) { x.proc.heap().free(p); }
uint32_t m_zone_memalign(Ctx& x, uint32_t, uint32_t align, uint32_t n) { return x.proc.heap().allocAligned(n, align); }
uint32_t m_default_zone(Ctx& x);
uint32_t m_zone_from_ptr(Ctx& x, uint32_t p) { return x.proc.heap().blockSize(p) ? m_default_zone(x) : 0; }
// Custom zones all map onto the single guest heap.
uint32_t m_create_zone(Ctx& x, uint32_t, uint32_t) { return m_default_zone(x); }
void m_destroy_zone(Ctx&, uint32_t) {}
void m_set_zone_name(Ctx&, uint32_t, GuestPtr) {}
uint32_t m_zone_name(Ctx& x, uint32_t) { static const char slotKey = 0; uint32_t& s = x.proc.processSlot(&slotKey); if (!s) s = x.proc.allocCString("DefaultMallocZone"); return s; }
uint32_t m_zone_valloc(Ctx& x, uint32_t, uint32_t n) { return x.proc.heap().allocAligned(n, 4096); }
uint32_t m_zone_pressure_relief(Ctx&, uint32_t, uint32_t) { return 0; }
void m_zone_statistics(Ctx& x, uint32_t, GuestPtr stats) { if (stats) for (uint32_t i = 0; i < 20; i += 4) x.mem.write<uint32_t>(stats + i, 0); }
void m_zone_log(Ctx&, uint32_t, uint32_t) {}
uint32_t m_zone_batch_malloc(Ctx& x, uint32_t, uint32_t n, GuestPtr results, uint32_t count) {
    uint32_t i = 0;
    for (; i < count; ++i) { const uint32_t a = x.proc.heap().alloc(n); if (!a) break; x.mem.write<uint32_t>(results + i * 4, a); }
    return i;
}
void m_zone_batch_free(Ctx& x, uint32_t, GuestPtr ptrs, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) { const uint32_t p = x.mem.read<uint32_t>(ptrs + i * 4); if (p) x.proc.heap().free(p); }
}
uint32_t m_default_zone(Ctx& x) {
    static const char zoneKey = 0;
    uint32_t& zone = x.proc.processSlot(&zoneKey);
    if (!zone) {
        zone = x.proc.allocStatic(80);
        const uint32_t intro = x.proc.allocStatic(64);
        auto fn = [&](const char* sym) { return x.proc.lookupSymbol(sym).value_or(0); };
        x.mem.write<uint32_t>(zone + 8,  fn("__hvm_zone_size"));
        x.mem.write<uint32_t>(zone + 12, fn("_malloc_zone_malloc"));
        x.mem.write<uint32_t>(zone + 16, fn("_malloc_zone_calloc"));
        x.mem.write<uint32_t>(zone + 20, fn("_malloc_zone_valloc"));
        x.mem.write<uint32_t>(zone + 24, fn("_malloc_zone_free"));
        x.mem.write<uint32_t>(zone + 28, fn("_malloc_zone_realloc"));
        x.mem.write<uint32_t>(zone + 32, fn("_malloc_destroy_zone"));
        x.mem.write<uint32_t>(zone + 36, m_zone_name(x, zone));
        x.mem.write<uint32_t>(zone + 40, fn("_malloc_zone_batch_malloc"));
        x.mem.write<uint32_t>(zone + 44, fn("_malloc_zone_batch_free"));
        x.mem.write<uint32_t>(zone + 48, intro);
        x.mem.write<uint32_t>(zone + 52, 8);
        x.mem.write<uint32_t>(zone + 56, fn("_malloc_zone_memalign"));
        x.mem.write<uint32_t>(zone + 60, fn("__hvm_zone_free_definite"));
        x.mem.write<uint32_t>(zone + 64, fn("_malloc_zone_pressure_relief"));
    }
    return zone;
}

// ----------------------------------------------------------- conversions ---

template <typename T, typename F>
T convert(Ctx& x, GuestPtr s, GuestPtr endp, F fn) {
    const std::string str = x.proc.readCString(s, 4096);
    char* end = nullptr;
    errno = 0;
    T v = fn(str.c_str(), &end);
    if (errno) setErrno(x, errno);
    if (endp) x.mem.write<uint32_t>(endp, s + uint32_t(end - str.c_str()));
    return v;
}
int32_t c_atoi(Ctx& x, GuestPtr s) { return int32_t(std::strtol(x.proc.readCString(s, 4096).c_str(), nullptr, 10)); }
int64_t c_atoll(Ctx& x, GuestPtr s) { return std::strtoll(x.proc.readCString(s, 4096).c_str(), nullptr, 10); }
double  c_atof(Ctx& x, GuestPtr s) { return std::strtod(x.proc.readCString(s, 4096).c_str(), nullptr); }
int32_t c_strtol(Ctx& x, GuestPtr s, GuestPtr e, int32_t base) {
    return convert<int32_t>(x, s, e, [&](const char* a, char** b) {
        long long v = std::strtoll(a, b, base);
        if (v > INT32_MAX) { errno = ERANGE; return INT32_MAX; }
        if (v < INT32_MIN) { errno = ERANGE; return INT32_MIN; }
        return int32_t(v);
    });
}
uint32_t c_strtoul(Ctx& x, GuestPtr s, GuestPtr e, int32_t base) {
    return convert<uint32_t>(x, s, e, [&](const char* a, char** b) {
        const char* p = a; while (std::isspace(uint8_t(*p))) ++p;
        const bool neg = *p == '-';
        unsigned long long v = std::strtoull(a, b, base);
        if (!neg && v > UINT32_MAX) { errno = ERANGE; return UINT32_MAX; }
        return uint32_t(v);
    });
}
int64_t c_strtoll(Ctx& x, GuestPtr s, GuestPtr e, int32_t base) { return convert<int64_t>(x, s, e, [&](const char* a, char** b) { return int64_t(std::strtoll(a, b, base)); }); }
uint64_t c_strtoull(Ctx& x, GuestPtr s, GuestPtr e, int32_t base) { return convert<uint64_t>(x, s, e, [&](const char* a, char** b) { return uint64_t(std::strtoull(a, b, base)); }); }
// ecvt / fcvt(double value, int ndigit, int* decpt, int* sign): the digits of |value| without a
// point, in a buffer the next call reuses. ecvt keeps ndigit significant digits; fcvt keeps
// ndigit digits after the point and drops leading zeros (0.0123, 3 -> "12", decpt -1).
// Dead Space formats its end-of-level stats with fcvt. value: r0:r1, ndigit: r2, decpt: r3,
// sign: on the stack.
void c_cvt(Ctx& x, bool fixed) {
    const uint64_t bits = uint64_t(x.cpu.r[0]) | (uint64_t(x.cpu.r[1]) << 32);
    double v;
    std::memcpy(&v, &bits, 8);
    const int nd = std::clamp(int32_t(x.cpu.r[2]), fixed ? 0 : 1, 100);
    const uint32_t decptP = x.cpu.r[3], signP = x.mem.read<uint32_t>(x.cpu.r[CPU::kSP]);
    std::string digits;
    int decpt = 0;
    const bool neg = std::signbit(v);
    const double a = std::fabs(v);
    char buf[512];
    if (std::isnan(a) || std::isinf(a)) {
        digits = std::isnan(a) ? "nan" : "inf";
    } else if (fixed) {
        std::snprintf(buf, sizeof buf, "%.*f", nd, a);
        const char* dot = std::strchr(buf, '.');
        std::string ip(buf, dot ? size_t(dot - buf) : std::strlen(buf)), fp(dot ? dot + 1 : "");
        if (ip != "0") { digits = ip + fp; decpt = int(ip.size()); }
        else {
            const size_t nz = fp.find_first_not_of('0');
            if (nz == std::string::npos) digits = std::string(size_t(std::max(nd, 1)), '0');
            else { digits = fp.substr(nz); decpt = -int(nz); }
        }
    } else {
        std::snprintf(buf, sizeof buf, "%.*e", nd - 1, a);   // d.ddde+XX
        const char* e = std::strchr(buf, 'e');
        for (const char* c = buf; c < e; ++c) if (*c != '.') digits += *c;
        decpt = a == 0 ? 0 : std::atoi(e + 1) + 1;
    }
    if (decptP) x.mem.write<int32_t>(decptP, decpt);
    if (signP) x.mem.write<int32_t>(signP, neg ? 1 : 0);
    static const char key = 0;
    uint32_t& out = x.proc.processSlot(&key);
    if (!out) out = x.proc.heap().allocZeroed(512);
    digits.resize(std::min<size_t>(digits.size(), 511));
    x.mem.copyIn(out, digits.c_str(), digits.size() + 1);
    x.cpu.r[0] = out;
}

double c_strtod(Ctx& x, GuestPtr s, GuestPtr e) { return convert<double>(x, s, e, [](const char* a, char** b) { return std::strtod(a, b); }); }
float  c_strtof(Ctx& x, GuestPtr s, GuestPtr e) { return convert<float>(x, s, e, [](const char* a, char** b) { return std::strtof(a, b); }); }

template <typename T, typename F>
T convertW(Ctx& x, GuestPtr s, GuestPtr endp, F fn) {
    std::string str;
    if (s) {
        for (size_t i = 0; i < 4096; ++i) {
            const uint32_t wc = x.mem.read<uint32_t>(s + uint32_t(i) * 4);
            if (!wc) break;
            str.push_back(wc < 0x80 ? char(wc) : '?');
        }
    }
    char* end = nullptr;
    errno = 0;
    T v = fn(str.c_str(), &end);
    if (errno) setErrno(x, errno);
    if (endp) x.mem.write<uint32_t>(endp, s + uint32_t(end - str.c_str()) * 4);
    return v;
}
int32_t  c_wcstol(Ctx& x, GuestPtr s, GuestPtr e, int32_t base) { return convertW<int32_t>(x, s, e, [&](const char* a, char** b) { return int32_t(std::strtoll(a, b, base)); }); }
uint32_t c_wcstoul(Ctx& x, GuestPtr s, GuestPtr e, int32_t base) { return convertW<uint32_t>(x, s, e, [&](const char* a, char** b) { return uint32_t(std::strtoull(a, b, base)); }); }
int64_t  c_wcstoll(Ctx& x, GuestPtr s, GuestPtr e, int32_t base) { return convertW<int64_t>(x, s, e, [&](const char* a, char** b) { return int64_t(std::strtoll(a, b, base)); }); }
uint64_t c_wcstoull(Ctx& x, GuestPtr s, GuestPtr e, int32_t base) { return convertW<uint64_t>(x, s, e, [&](const char* a, char** b) { return uint64_t(std::strtoull(a, b, base)); }); }
double   c_wcstod(Ctx& x, GuestPtr s, GuestPtr e) { return convertW<double>(x, s, e, [](const char* a, char** b) { return std::strtod(a, b); }); }
float    c_wcstof(Ctx& x, GuestPtr s, GuestPtr e) { return convertW<float>(x, s, e, [](const char* a, char** b) { return std::strtof(a, b); }); }

int32_t c_abs(Ctx&, int32_t v) { return v < 0 ? -v : v; }
int64_t c_llabs(Ctx&, int64_t v) { return v < 0 ? -v : v; }
// div_t / ldiv_t are 8 bytes, so they're returned through a hidden pointer.
void c_div(Ctx& x, GuestPtr out, int32_t n, int32_t d) {
    if (!d) { x.mem.write<uint32_t>(out, 0); x.mem.write<uint32_t>(out + 4, 0); return; }
    x.mem.write<int32_t>(out, n / d);
    x.mem.write<int32_t>(out + 4, n % d);
}

// --------------------------------------------------------------- sorting ---

// Guest ARMv7 implementations of qsort, qsort_r, and bsearch so every comparator
// call stays inside the interpreter loop without an Engine::callGuest round trip.
#include "GuestSort.inc"

// ---------------------------------------------------------------- random ---

struct IoPolicy {
    explicit IoPolicy(Process&) {}
    std::atomic<int32_t> policy[3] = {0, 0, 0};   // process, thread (one value: no per-thread I/O), darwin bg
};
int32_t io_setPolicy(Ctx& x, int32_t type, int32_t scope, int32_t policy) {
    if (type != 0 || scope < 0 || scope > 2 || policy < 0 || policy > 5) { setErrno(x, EINVAL); return -1; }
    x.proc.service<IoPolicy>().policy[scope] = policy;
    return 0;
}
int32_t io_getPolicy(Ctx& x, int32_t type, int32_t scope) {
    if (type != 0 || scope < 0 || scope > 2) { setErrno(x, EINVAL); return -1; }
    return x.proc.service<IoPolicy>().policy[scope];
}
// random(): BSD's additive feedback generator (TYPE_3: 31 words, separation 3), seeded with the
// Park-Miller generator and stepped 310 times. A game that builds a level from a seed must get the
// phone's numbers: srandom(1) starts 1804289383, 846930886, 1681692777.
struct BsdRandom {
    uint32_t r[31];
    unsigned f = 3, b = 0;
    BsdRandom() { seed(1); }
    void seed(uint32_t s) {
        r[0] = s;
        for (int i = 1; i < 31; ++i) {
            const int32_t v = r[i - 1] ? int32_t(r[i - 1]) : 123459876;
            const int32_t next = 16807 * (v % 127773) - 2836 * (v / 127773);
            r[i] = uint32_t(next < 0 ? next + 0x7FFFFFFF : next);
        }
        f = 3;
        b = 0;
        for (int i = 0; i < 310; ++i) (*this)();
    }
    uint32_t operator()() {
        const uint32_t v = (r[f] += r[b]) >> 1;
        f = (f + 1) % 31;
        b = (b + 1) % 31;
        return v;
    }
};
// drand48() and friends: the 48-bit linear congruential generator POSIX specifies. Android's rand()
// was lrand48() before Android 5.
struct Rand48 {
    uint64_t x = 0x1234ABCD330Eull, a = 0x5DEECE66Dull, c = 0xB;
    static constexpr uint64_t kMask = (1ull << 48) - 1;
    uint64_t step(uint64_t v) const { return (v * a + c) & kMask; }
    void seed(uint32_t s) { x = uint64_t(s) << 16 | 0x330E; a = 0x5DEECE66Dull; c = 0xB; }
};

struct RandState {
    explicit RandState(Process& p) : arc(uint32_t(p.entropy())) {}
    std::mutex mu;
    uint32_t next = 1;            // rand()
    BsdRandom random;             // random()
    Rand48 rand48;                 // drand48() and friends
    std::mt19937 arc;              // arc4random: seeded from the session (runtime/Session.hpp)
};
// Darwin/FreeBSD rand(): Park–Miller "minimal standard" generator.
int32_t r_rand(Ctx& x) {
    auto& s = x.proc.service<RandState>();
    std::lock_guard<std::mutex> lk(s.mu);
    long ctx = long(s.next);
    if (ctx == 0) ctx = 123459876;
    const long hi = ctx / 127773, lo = ctx % 127773;
    long v = 16807 * lo - 2836 * hi;
    if (v < 0) v += 0x7FFFFFFF;
    s.next = uint32_t(v);
    return int32_t(uint32_t(v) % (uint32_t(0x7FFFFFFF) + 1));
}
void r_srand(Ctx& x, uint32_t seed) {
    auto& session = x.proc.session();
    if (session.replayingDetails()) {
        if (auto v = session.replayRngSeed("srand")) seed = uint32_t(*v);
    } else if (session.recordingDetails()) {
        session.recordRngSeed("srand", seed, x.proc.sessionMs(), x.proc.sessionSwaps(), x.proc.sessionHooks());
    }
    auto& s = x.proc.service<RandState>(); std::lock_guard<std::mutex> lk(s.mu); s.next = seed;
}
int32_t r_random(Ctx& x) { auto& s = x.proc.service<RandState>(); std::lock_guard<std::mutex> lk(s.mu); return int32_t(s.random() & 0x7FFFFFFF); }
void r_srandom(Ctx& x, uint32_t seed) {
    auto& session = x.proc.session();
    if (session.replayingDetails()) {
        if (auto v = session.replayRngSeed("srandom")) seed = uint32_t(*v);
    } else if (session.recordingDetails()) {
        session.recordRngSeed("srandom", seed, x.proc.sessionMs(), x.proc.sessionSwaps(), x.proc.sessionHooks());
    }
    auto& s = x.proc.service<RandState>(); std::lock_guard<std::mutex> lk(s.mu); s.random.seed(seed);
}
uint32_t r_arc4random(Ctx& x) { auto& s = x.proc.service<RandState>(); std::lock_guard<std::mutex> lk(s.mu); return uint32_t(s.arc()); }
uint32_t r_arc4random_uniform(Ctx& x, uint32_t upper) {
    if (upper < 2) return 0;
    auto& s = x.proc.service<RandState>();
    std::lock_guard<std::mutex> lk(s.mu);
    return std::uniform_int_distribution<uint32_t>(0, upper - 1)(s.arc);
}
void r_arc4random_buf(Ctx& x, GuestPtr buf, uint32_t n) {
    auto& s = x.proc.service<RandState>();
    std::lock_guard<std::mutex> lk(s.mu);
    for (uint32_t i = 0; i < n; ++i) x.mem.write<uint8_t>(buf + i, uint8_t(s.arc()));
}
// One step of the shared state, or of the caller's own three 16-bit words.
uint64_t rand48Next(Ctx& x, GuestPtr own) {
    auto& s = x.proc.service<RandState>();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!own) return s.rand48.x = s.rand48.step(s.rand48.x);
    const uint64_t v = s.rand48.step(x.mem.read<uint16_t>(own) | uint64_t(x.mem.read<uint16_t>(own + 2)) << 16 | uint64_t(x.mem.read<uint16_t>(own + 4)) << 32);
    for (uint32_t i = 0; i < 3; ++i) x.mem.write<uint16_t>(own + i * 2, uint16_t(v >> (16 * i)));
    return v;
}
double r_drand48(Ctx& x) { return std::ldexp(double(rand48Next(x, 0)), -48); }
double r_erand48(Ctx& x, GuestPtr own) { return std::ldexp(double(rand48Next(x, own)), -48); }
int32_t r_lrand48(Ctx& x) { return int32_t(rand48Next(x, 0) >> 17); }
int32_t r_nrand48(Ctx& x, GuestPtr own) { return int32_t(rand48Next(x, own) >> 17); }
int32_t r_mrand48(Ctx& x) { return int32_t(uint32_t(rand48Next(x, 0) >> 16)); }
int32_t r_jrand48(Ctx& x, GuestPtr own) { return int32_t(uint32_t(rand48Next(x, own) >> 16)); }
void r_srand48(Ctx& x, int32_t seed) {
    auto& session = x.proc.session();
    if (session.replayingDetails()) {
        if (auto v = session.replayRngSeed("srand48")) seed = int32_t(*v);
    } else if (session.recordingDetails()) {
        session.recordRngSeed("srand48", uint32_t(seed), x.proc.sessionMs(), x.proc.sessionSwaps(), x.proc.sessionHooks());
    }
    auto& s = x.proc.service<RandState>();
    std::lock_guard<std::mutex> lk(s.mu);
    s.rand48.seed(uint32_t(seed));
}
// unsigned short* seed48(unsigned short[3]): sets the whole state, answers the old one.
uint32_t r_seed48(Ctx& x, GuestPtr own) {
    static const char key = 0;
    uint32_t& old = x.proc.processSlot(&key);
    if (!old) old = x.proc.heap().allocZeroed(8);
    auto& s = x.proc.service<RandState>();
    std::lock_guard<std::mutex> lk(s.mu);
    uint64_t v = 0;
    for (uint32_t i = 0; i < 3; ++i) v |= uint64_t(x.mem.read<uint16_t>(own + i * 2)) << (16 * i);
    for (uint32_t i = 0; i < 3; ++i) x.mem.write<uint16_t>(old + i * 2, uint16_t(s.rand48.x >> (16 * i)));
    s.rand48 = Rand48{};
    s.rand48.x = v;
    return old;
}
// int rand_r(unsigned*): rand()'s generator on the caller's own seed.
int32_t r_rand_r(Ctx& x, GuestPtr seed) {
    int64_t v = x.mem.read<uint32_t>(seed);
    if (!v) v = 123459876;
    v = 16807 * (v % 127773) - 2836 * (v / 127773);
    if (v < 0) v += 0x7FFFFFFF;
    x.mem.write<uint32_t>(seed, uint32_t(v));
    return int32_t(uint32_t(v) % 0x80000000u);
}

// ----------------------------------------------------------- environment ---

uint32_t e_getenv(Ctx& x, GuestPtr name) { return x.proc.getenvAddr(x.proc.readCString(name)); }
int32_t e_setenv(Ctx& x, GuestPtr name, GuestPtr value, int32_t overwrite) {
    const std::string n = x.proc.readCString(name);
    if (!overwrite && x.proc.getenvAddr(n)) return 0;
    x.proc.setenv(n, x.proc.readCString(value));
    return 0;
}
int32_t e_unsetenv(Ctx& x, GuestPtr name) { x.proc.setenv(x.proc.readCString(name), ""); return 0; }
int32_t e_putenv(Ctx& x, GuestPtr s) {
    const std::string kv = x.proc.readCString(s);
    const size_t eq = kv.find('=');
    if (eq != std::string::npos) x.proc.setenv(kv.substr(0, eq), kv.substr(eq + 1));
    return 0;
}
uint32_t e_realpath(Ctx& x, GuestPtr path, GuestPtr resolved) {
    std::error_code ec;
    const auto p = std::filesystem::weakly_canonical(x.proc.hostPath(x.proc.readCString(path)), ec);
    if (ec) { setErrno(x, ENOENT); return 0; }
    const std::string s = x.proc.guestPath(p.string());
    if (!resolved) return x.proc.allocCString(s);
    x.mem.copyIn(resolved, s.c_str(), std::min<size_t>(s.size() + 1, 1024));
    return resolved;
}
// glob(3) over the host's glob, with the pattern mapped to the app's files and the matches
// mapped back. Darwin's 32-bit glob_t: pathc, matchc, offs, flags, pathv, then five
// callback pointers (GLOB_ALTDIRFUNC, not supported). The match list is one guest block:
// the pointer array followed by the strings, released by globfree.
int32_t e_glob(Ctx& x, GuestPtr pattern, int32_t flags, GuestPtr errfunc, GuestPtr g) {
    constexpr int kAppend = 0x1, kDoOffs = 0x2, kErr = 0x4, kMark = 0x8, kNoCheck = 0x10, kNoSort = 0x20, kAltDir = 0x40,
                  kBrace = 0x80, kNoEscape = 0x2000, kTilde = 0x800;
    if (!pattern || !g || (flags & kAltDir) || errfunc) {
        if (errfunc || (flags & kAltDir)) x.proc.logf(LogLevel::Warning, "glob: error callbacks and GLOB_ALTDIRFUNC are not supported");
        if (!pattern || !g || (flags & kAltDir)) return -1;   // GLOB_NOSPACE
    }
    // The folder at the start of the pattern is named like any path. What follows can match anything, so it isn't one yet:
    // "none*/../save.dat" finds nothing, however it reads.
    const std::string pat = x.proc.readCString(pattern);
    const size_t magic = pat.find_first_of("*?[{\\"), slash = magic == std::string::npos ? magic : pat.rfind('/', magic);
    const size_t cut = magic == std::string::npos ? pat.size() : slash == std::string::npos ? 0 : slash + 1;
    std::string folder = pat.substr(0, cut);
    int hf = 0;
    if (flags & kErr) hf |= GLOB_ERR;
    if (flags & kMark) hf |= GLOB_MARK;
    if (flags & kNoSort) hf |= GLOB_NOSORT;
    if (flags & kNoEscape) hf |= GLOB_NOESCAPE;
#ifdef GLOB_BRACE
    if (flags & kBrace) hf |= GLOB_BRACE;
#endif
    // "~" is the game's home (hostPath knows it), not the host's. Relative to the game's folder, not to the host's.
    const bool absolute = !pat.empty() && (pat[0] == '/' || (pat[0] == '~' && (flags & kTilde)));
    std::string from = absolute ? std::string() : x.proc.guestCwd();
    if (!absolute && !from.ends_with('/')) from += '/';
    std::string start = x.proc.hostPath(from + folder);
    if (absolute && pat[0] == '~') folder = x.proc.guestPath(start);   // told as the full path
    if (cut < pat.size() && !start.ends_with('/')) start += '/';
    if (cut < pat.size() && cut && !folder.ends_with('/')) folder += '/';
    glob_t hg{};
    const int r = ::glob((start + pat.substr(cut)).c_str(), hf, nullptr, &hg);
    std::vector<std::string> found;
    if (r == 0) for (size_t i = 0; i < hg.gl_pathc; ++i) {
        const std::string match = hg.gl_pathv[i];
        if (x.proc.fenced(match) == match) found.push_back(folder + match.substr(start.size()));
    }
    ::globfree(&hg);
    if (r == GLOB_NOSPACE) return -1;
    if (r == GLOB_ABORTED) return -2;
    const bool noMatch = found.empty();
    if (noMatch && (flags & kNoCheck)) found.push_back(pat);
    // Keep what an earlier call put there (GLOB_APPEND), then add the new matches.
    std::vector<std::string> all;
    const uint32_t offs = (flags & kDoOffs) ? x.mem.read<uint32_t>(g + 8) : 0;
    const GuestPtr oldv = x.mem.read<uint32_t>(g + 16);
    if ((flags & kAppend) && oldv) {
        const uint32_t n = x.mem.read<uint32_t>(g);
        for (uint32_t i = 0; i < n; ++i) all.push_back(x.proc.readCString(x.mem.read<uint32_t>(oldv + (offs + i) * 4)));
    }
    all.insert(all.end(), found.begin(), found.end());
    if (!(flags & kAppend)) {
        x.mem.write<uint32_t>(g, 0);
        x.mem.write<uint32_t>(g + 4, 0);
        x.mem.write<uint32_t>(g + 16, 0);
    }
    if (noMatch && !(flags & kNoCheck)) return -3;   // GLOB_NOMATCH
    uint32_t bytes = (offs + uint32_t(all.size()) + 1) * 4;
    for (const auto& s : all) bytes += uint32_t(s.size()) + 1;
    const GuestPtr block = x.proc.heap().allocZeroed(bytes);
    if (!block) return -1;
    GuestPtr str = block + (offs + uint32_t(all.size()) + 1) * 4;
    for (size_t i = 0; i < all.size(); ++i) {
        x.mem.write<uint32_t>(block + (offs + uint32_t(i)) * 4, str);
        x.mem.copyIn(str, all[i].c_str(), all[i].size() + 1);
        str += uint32_t(all[i].size()) + 1;
    }
    if ((flags & kAppend) && oldv) x.proc.heap().free(oldv);
    x.mem.write<uint32_t>(g, uint32_t(all.size()));
    x.mem.write<uint32_t>(g + 4, uint32_t(found.size()));
    x.mem.write<uint32_t>(g + 12, uint32_t(flags));
    x.mem.write<uint32_t>(g + 16, block);
    return 0;
}
void e_globfree(Ctx& x, GuestPtr g) {
    if (!g) return;
    if (const GuestPtr v = x.mem.read<uint32_t>(g + 16)) x.proc.heap().free(v);
    x.mem.write<uint32_t>(g, 0);
    x.mem.write<uint32_t>(g + 16, 0);
}
uint32_t e_mktemp(Ctx& x, GuestPtr tmpl) {
    std::string t = x.proc.readCString(tmpl);
    static const char chars[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    for (char& c : t) if (c == 'X') c = chars[r_arc4random_uniform(x, 36)];
    x.mem.copyIn(tmpl, t.c_str(), t.size());
    return tmpl;
}
int32_t e_mkstemp(Ctx& x, GuestPtr tmpl) {
    for (int tries = 0; tries < 100; ++tries) {
        const std::string original = x.proc.readCString(tmpl);
        e_mktemp(x, tmpl);
        const std::string p = x.proc.hostPath(x.proc.readCString(tmpl));
        const int fd = ::open(p.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) return fd;
        x.mem.copyIn(tmpl, original.c_str(), original.size());
    }
    setErrno(x, EEXIST);
    return -1;
}
int32_t e_system(Ctx&, GuestPtr) { return -1; }

// ------------------------------------------------------------------ exit ---

void p_exit(Ctx& x, int32_t code) {
    static thread_local bool inExit = false;
    if (!inExit) {
        inExit = true;
        try { x.proc.runAtExitHandlers(x.cpu); } catch (...) { inExit = false; throw; }
        inExit = false;
    }
    flushGuestStdio(x.proc);
    x.proc.exit(code);
}
void p__exit(Ctx& x, int32_t code) { flushGuestStdio(x.proc); x.proc.exit(code); }
void p_abort(Ctx& x) {
    flushGuestStdio(x.proc);
    throw std::runtime_error("abort() called by the app");
}
int32_t p_atexit(Ctx& x, GuestPtr fn) { x.proc.addAtExit(fn, 0, false); return 0; }
int32_t p_cxa_atexit(Ctx& x, GuestPtr fn, GuestPtr arg, GuestPtr) { x.proc.addAtExit(fn, arg, true); return 0; }
void p_assert_rtn(Ctx& x, GuestPtr func, GuestPtr file, int32_t line, GuestPtr expr) {
    flushGuestStdio(x.proc);
    throw std::runtime_error("Assertion failed: (" + x.proc.readCString(expr) + "), function " + x.proc.readCString(func) +
                             ", file " + x.proc.readCString(file) + ", line " + std::to_string(line));
}

} // namespace

void registerLibcStdlib(Process& p) {
    p.def<&m_malloc>("_malloc");
    p.def<&m_calloc>("_calloc");
    p.def<&m_realloc>("_realloc");
    p.def<&m_reallocf>("_reallocf");
    p.def<&m_free>("_free");
    p.def<&m_valloc>("_valloc");
    p.def<&m_posix_memalign>("_posix_memalign");
    p.def<&m_malloc_size>("_malloc_size");
    p.def<&m_sbrk>("_sbrk");
    supportDef<&m_brk>(p, "_brk", SupportStatus::Real, "Darwin's brk() always returns -1; sbrk() is the emulated one");
    p.def<&m_malloc_good_size>("_malloc_good_size");
    p.def<&m_default_zone>("_malloc_default_zone");
    p.def<&m_zone_size>("__hvm_zone_size");
    p.def<&m_zone_free_definite>("__hvm_zone_free_definite");
    p.def<&m_zone_malloc>("_malloc_zone_malloc");
    p.def<&m_zone_calloc>("_malloc_zone_calloc");
    p.def<&m_zone_realloc>("_malloc_zone_realloc");
    p.def<&m_zone_free>("_malloc_zone_free");
    p.def<&m_zone_memalign>("_malloc_zone_memalign");
    p.def<&m_zone_from_ptr>("_malloc_zone_from_ptr");
    p.def<&m_create_zone>("_malloc_create_zone");
    p.def<&m_destroy_zone>("_malloc_destroy_zone");
    p.def<&m_set_zone_name>("_malloc_set_zone_name");
    p.def<&m_zone_name>("_malloc_get_zone_name");
    p.def<&m_zone_valloc>("_malloc_zone_valloc");
    p.def<&m_zone_pressure_relief>("_malloc_zone_pressure_relief");
    p.def<&m_zone_statistics>("_malloc_zone_statistics");
    p.def<&m_zone_log>("_malloc_zone_log");
    p.def<&m_zone_batch_malloc>("_malloc_zone_batch_malloc");
    p.def<&m_zone_batch_free>("_malloc_zone_batch_free");
    p.def<&m_default_zone>("_malloc_default_purgeable_zone");
    p.def<&c_atoi>("_atoi");
    p.def<&c_atoi>("_atol");
    p.def<&c_atoll>("_atoll");
    p.def<&c_atof>("_atof");
    p.def<&c_strtol>("_strtol");
    p.def<&c_strtoul>("_strtoul");
    p.def<&c_strtoll>("_strtoll");
    p.def<&c_strtoll>("_strtoq");
    p.def<&c_strtoull>("_strtoull");
    p.def<&c_strtoull>("_strtouq");
    p.def<&c_strtod>("_strtod");
    p.defineFunction("_fcvt", [](Ctx& x) { c_cvt(x, true); });
    p.defineFunction("_ecvt", [](Ctx& x) { c_cvt(x, false); });
    p.def<&c_strtof>("_strtof");
    p.def<&c_wcstol>("_wcstol");
    p.def<&c_wcstoul>("_wcstoul");
    p.def<&c_wcstoll>("_wcstoll");
    p.def<&c_wcstoull>("_wcstoull");
    p.def<&c_wcstod>("_wcstod");
    p.def<&c_wcstof>("_wcstof");
    p.def<&c_abs>("_abs");
    p.def<&c_abs>("_labs");
    p.def<&c_llabs>("_llabs");
    p.def<&c_div>("_div");
    p.def<&c_div>("_ldiv");
    {
        constexpr uint32_t kGuestSortCodeBase = 0x0FFFC000u;
        constexpr uint32_t kGuestSortCodePage = 16384u; // 16 KB aligned for Apple Silicon host pages
        static_assert(sizeof(kGuestSortCode) <= kGuestSortCodePage);
        p.mem().map(kGuestSortCodeBase, kGuestSortCodePage, Memory::kProtRW);
        std::memcpy(p.mem().host(kGuestSortCodeBase), kGuestSortCode, sizeof(kGuestSortCode));
        p.mem().protect(kGuestSortCodeBase, kGuestSortCodePage, Memory::kProtRX);
        p.defineData("_qsort", kGuestSortCodeBase + kGuestQsortOffset);
        p.defineData("_qsort_r", kGuestSortCodeBase + kGuestQsortROffset);
        p.defineData("_bsearch", kGuestSortCodeBase + kGuestBsearchOffset);
    }
    p.def<&r_rand>("_rand");
    p.def<&r_srand>("_srand");
    p.def<&r_random>("_random");
    p.def<&r_srandom>("_srandom");
    // srandomdev(): seed random() from the host's entropy.
    p.def<+[](Ctx& x) { r_srandom(x, uint32_t(x.proc.entropy())); }>("_srandomdev");
    p.def<&r_arc4random>("_arc4random");
    // setiopolicy_np(iotype, scope, policy) (Crossy Road #532): the host schedules I/O; the policy
    // is remembered so getiopolicy_np reads it back. IOPOL_TYPE_DISK = 0; IOPOL_DEFAULT = 0.
    p.def<&io_setPolicy>("_setiopolicy_np");
    p.def<&io_getPolicy>("_getiopolicy_np");
    p.def<&r_arc4random_uniform>("_arc4random_uniform");
    p.def<&r_arc4random_buf>("_arc4random_buf");
    p.def<&r_drand48>("_drand48");
    p.def<&r_srand48>("_srand48");
    p.def<&r_lrand48>("_lrand48");
    p.def<&r_erand48>("_erand48");
    p.def<&r_nrand48>("_nrand48");
    p.def<&r_mrand48>("_mrand48");
    p.def<&r_jrand48>("_jrand48");
    p.def<&r_seed48>("_seed48");
    p.def<&r_rand_r>("_rand_r");
    p.def<&e_getenv>("_getenv");
    p.def<&e_setenv>("_setenv");
    p.def<&e_unsetenv>("_unsetenv");
    p.def<&e_putenv>("_putenv");
    p.def<&e_realpath>("_realpath");
    p.def<&e_realpath>("_realpath$DARWIN_EXTSN");
    supportDef<&e_glob>(p, "_glob", SupportStatus::Approx, "host glob on the app's files; no error callback or GLOB_ALTDIRFUNC");
    supportDef<&e_glob>(p, "_glob$INODE64", SupportStatus::Approx, "host glob on the app's files; no error callback or GLOB_ALTDIRFUNC");
    supportDef<&e_globfree>(p, "_globfree", SupportStatus::Real, "frees the match list glob made");
    p.def<&e_mktemp>("_mktemp");
    p.def<&e_mkstemp>("_mkstemp");
    p.def<&e_system>("_system");
    p.def<&p_exit>("_exit");
    p.def<&p__exit>("__exit");
    p.def<&p_abort>("_abort");
    p.def<&p_atexit>("_atexit");
    p.def<&p_cxa_atexit>("___cxa_atexit");
    p.def<&p_assert_rtn>("___assert_rtn");
}

} // namespace Hydrogen::Runtime
