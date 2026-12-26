// HydrogenVM — time and sleeping.
#include "runtime/Process.hpp"
#include "core/cpu/Engine.hpp"
#include <chrono>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sys/time.h>
#include <thread>

namespace Hydrogen::Runtime {
namespace {

using Clock = GuestClock;

// Guest struct tm: nine ints, long tm_gmtoff, char *tm_zone (44 bytes).
void storeTm(Ctx& x, GuestPtr out, const std::tm& t) {
    const int32_t f[9] = {t.tm_sec, t.tm_min, t.tm_hour, t.tm_mday, t.tm_mon, t.tm_year, t.tm_wday, t.tm_yday, t.tm_isdst};
    for (int i = 0; i < 9; ++i) x.mem.write<int32_t>(out + uint32_t(i) * 4, f[i]);
    x.mem.write<int32_t>(out + 36, int32_t(t.tm_gmtoff));
    x.mem.write<uint32_t>(out + 40, x.proc.internCString(t.tm_zone ? t.tm_zone : "UTC"));
}
std::tm loadTm(Ctx& x, GuestPtr in) {
    std::tm t{};
    int32_t f[9];
    for (int i = 0; i < 9; ++i) f[i] = x.mem.read<int32_t>(in + uint32_t(i) * 4);
    t.tm_sec = f[0]; t.tm_min = f[1]; t.tm_hour = f[2]; t.tm_mday = f[3]; t.tm_mon = f[4];
    t.tm_year = f[5]; t.tm_wday = f[6]; t.tm_yday = f[7]; t.tm_isdst = f[8];
    t.tm_gmtoff = x.mem.read<int32_t>(in + 36);
    return t;
}

// Sleep in slices so a stop request isn't held up by a long sleep.
void sleepFor(Ctx& x, std::chrono::nanoseconds d) {
    BlockedScope blocked(x.proc, "sleep (usleep/nanosleep/sleep)");
    const auto end = Clock::now() + d;
    while (Clock::now() < end) {
        if (x.proc.stopping()) throw ProcessExit(0, "stopping");
        if (x.cpu.async_pending.load(std::memory_order_acquire)) x.proc.engine().runSafepoint(x.cpu);   // signal handlers
        std::this_thread::sleep_for(Clock::until(end, std::chrono::milliseconds(20)));
    }
}

int32_t t_time(Ctx& x, GuestPtr out) {
    const int32_t t = int32_t(x.proc.wallNowNs() / 1000000000);
    if (out) x.mem.write<int32_t>(out, t);
    return t;
}
int32_t t_gettimeofday(Ctx& x, GuestPtr tv, GuestPtr tz) {
    const int64_t now = x.proc.wallNowNs();
    if (tv) { x.mem.write<int32_t>(tv, int32_t(now / 1000000000)); x.mem.write<int32_t>(tv + 4, int32_t(now / 1000 % 1000000)); }
    if (tz) { x.mem.write<int32_t>(tz, 0); x.mem.write<int32_t>(tz + 4, 0); }
    return 0;
}
// The processor time used so far. Games measure their frames with it, so it follows the speed too.
struct ProcessorTime {
    explicit ProcessorTime(Process&) {}
    std::mutex mu;
    double last = 0, game = 0;   // microseconds
};
uint32_t t_clock(Ctx& x) {
    auto& t = x.proc.service<ProcessorTime>();
    std::lock_guard<std::mutex> lk(t.mu);
    const double now = double(std::clock()) * (1000000.0 / CLOCKS_PER_SEC);
    t.game += (now - t.last) * (t.last > 0 ? Clock::speed() : 1);
    t.last = now;
    return uint32_t(uint64_t(t.game));
}
uint64_t t_mach_absolute_time(Ctx& x) {
    auto& session = x.proc.session();
    if (session.replayingDetails()) {
        if (auto v = session.replayClockRead("mach_absolute")) return *v;
    }
    const uint64_t now = uint64_t(Clock::nowNs());
    if (session.recordingDetails())
        session.recordClockRead("mach_absolute", now, x.proc.sessionMs(), x.proc.sessionSwaps(), x.proc.sessionHooks());
    return now;
}
int32_t t_mach_timebase_info(Ctx& x, GuestPtr info) {
    x.mem.write<uint32_t>(info, 1);       // mach_absolute_time() is in nanoseconds here
    x.mem.write<uint32_t>(info + 4, 1);
    return 0;
}
int32_t t_usleep(Ctx& x, uint32_t us) { sleepFor(x, std::chrono::microseconds(us)); return 0; }
uint32_t t_sleep(Ctx& x, uint32_t s) { sleepFor(x, std::chrono::seconds(s)); return 0; }
int32_t t_nanosleep(Ctx& x, GuestPtr req, GuestPtr rem) {
    const int64_t s = x.mem.read<int32_t>(req), ns = x.mem.read<int32_t>(req + 4);
    sleepFor(x, std::chrono::seconds(s) + std::chrono::nanoseconds(ns));
    if (rem) { x.mem.write<uint32_t>(rem, 0); x.mem.write<uint32_t>(rem + 4, 0); }
    return 0;
}
// clock_gettime arrived in iOS 10.
int32_t t_clock_gettime(Ctx& x, uint32_t clk, GuestPtr ts) {
    if (!ts) return -1;
    timespec v;
    if (clk == 0) {
        const int64_t now = x.proc.wallNowNs();
        v.tv_sec = time_t(now / 1000000000);
        v.tv_nsec = long(now % 1000000000);
    } else if (auto rec = x.proc.session().replayingDetails()
                              ? x.proc.session().replayClockRead("monotonic") : std::nullopt) {
        v.tv_sec = time_t(*rec / 1000000000ULL);
        v.tv_nsec = long(*rec % 1000000000ULL);
    } else {
        ::clock_gettime(CLOCK_MONOTONIC, &v);
        if (const int64_t lead = Clock::leadNs()) {
            const int64_t ns = int64_t(v.tv_sec) * 1000000000LL + v.tv_nsec + lead;
            v.tv_sec = time_t(ns / 1000000000);
            v.tv_nsec = long(ns % 1000000000);
        }
        if (x.proc.session().recordingDetails()) {
            const uint64_t ns = uint64_t(v.tv_sec) * 1000000000ULL + uint64_t(v.tv_nsec);
            x.proc.session().recordClockRead("monotonic", ns, x.proc.sessionMs(), x.proc.sessionSwaps(), x.proc.sessionHooks());
        }
    }
    x.mem.write<int32_t>(ts, int32_t(v.tv_sec));
    x.mem.write<int32_t>(ts + 4, int32_t(v.tv_nsec));
    return 0;
}

uint32_t t_localtime_r(Ctx& x, GuestPtr tp, GuestPtr out) {
    const time_t t = x.mem.read<int32_t>(tp);
    std::tm r;
    ::localtime_r(&t, &r);
    storeTm(x, out, r);
    return out;
}
uint32_t t_gmtime_r(Ctx& x, GuestPtr tp, GuestPtr out) {
    const time_t t = x.mem.read<int32_t>(tp);
    std::tm r;
    ::gmtime_r(&t, &r);
    storeTm(x, out, r);
    return out;
}
uint32_t tmBuffer(Ctx& x) {
    static const char bufKey = 0; uint32_t& buf = x.proc.threadSlot(&bufKey);
    if (!buf) buf = x.proc.allocStatic(64);
    return buf;
}
uint32_t t_localtime(Ctx& x, GuestPtr tp) { return t_localtime_r(x, tp, tmBuffer(x)); }
uint32_t t_gmtime(Ctx& x, GuestPtr tp) { return t_gmtime_r(x, tp, tmBuffer(x)); }
int32_t t_mktime(Ctx& x, GuestPtr in) {
    std::tm t = loadTm(x, in);
    const time_t r = std::mktime(&t);
    storeTm(x, in, t);
    return int32_t(r);
}
int32_t t_timegm(Ctx& x, GuestPtr in) { std::tm t = loadTm(x, in); return int32_t(::timegm(&t)); }
uint32_t t_strptime(Ctx& x, GuestPtr s, GuestPtr fmt, GuestPtr tm) {
    std::tm t = loadTm(x, tm);
    const std::string s_str = x.proc.readCString(s);
    const char* r = ::strptime(s_str.c_str(), x.proc.readCString(fmt).c_str(), &t);
    if (!r) return 0;
    storeTm(x, tm, t);
    return s + uint32_t(r - s_str.c_str());
}
uint32_t t_strftime(Ctx& x, GuestPtr buf, uint32_t max, GuestPtr fmt, GuestPtr tmp) {
    std::tm t = loadTm(x, tmp);
    std::string out(max ? max : 1, '\0');
    const size_t n = std::strftime(out.data(), out.size(), x.proc.readCString(fmt).c_str(), &t);
    if (n && max) x.mem.copyIn(buf, out.c_str(), n + 1);
    return uint32_t(n);
}
double t_difftime(Ctx&, int32_t a, int32_t b) { return double(a) - double(b); }
uint32_t t_ctime(Ctx& x, GuestPtr tp) {
    const time_t t = x.mem.read<int32_t>(tp);
    char b[64];
    ::ctime_r(&t, b);
    static const char bufKey = 0; uint32_t& buf = x.proc.threadSlot(&bufKey);
    if (!buf) buf = x.proc.allocStatic(64);
    x.mem.copyIn(buf, b, std::strlen(b) + 1);
    return buf;
}
void t_tzset(Ctx&) {}

} // namespace

void registerLibcTime(Process& p) {
    p.def<&t_time>("_time");
    p.def<&t_gettimeofday>("_gettimeofday");
    p.def<&t_clock>("_clock");
    p.def<&t_mach_absolute_time>("_mach_absolute_time");
    p.def<&t_mach_timebase_info>("_mach_timebase_info");
    p.def<&t_usleep>("_usleep");
    p.def<&t_sleep>("_sleep");
    p.def<&t_nanosleep>("_nanosleep");
    p.def<&t_clock_gettime>("_clock_gettime");
    p.def<&t_localtime>("_localtime");
    p.def<&t_localtime_r>("_localtime_r");
    p.def<&t_gmtime>("_gmtime");
    p.def<&t_gmtime_r>("_gmtime_r");
    p.def<&t_mktime>("_mktime");
    p.def<&t_timegm>("_timegm");
    p.def<&t_strptime>("_strptime");
    p.def<&t_strftime>("_strftime");
    p.def<&t_difftime>("_difftime");
    p.def<&t_ctime>("_ctime");
    p.def<&t_tzset>("_tzset");
}

} // namespace Hydrogen::Runtime
