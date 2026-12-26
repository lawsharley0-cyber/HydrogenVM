#include "runtime/HostThread.hpp"

#ifdef __APPLE__
#include <mach/mach.h>
#include <pthread.h>
#else
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace Hydrogen::Runtime {

#ifdef __APPLE__
uint32_t hostThreadId() { return pthread_mach_thread_np(pthread_self()); }
std::optional<double> cpuTimeIfAsleep(uint32_t id) {
    thread_basic_info_data_t info;
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    if (!id || thread_info(thread_act_t(id), THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count) != KERN_SUCCESS) return std::nullopt;
    if (info.run_state != TH_STATE_WAITING) return std::nullopt;
    const auto seconds = [](const time_value_t& t) { return double(t.seconds) + double(t.microseconds) * 1e-6; };
    return seconds(info.user_time) + seconds(info.system_time);
}
#else
uint32_t hostThreadId() { return uint32_t(::syscall(SYS_gettid)); }
std::optional<double> cpuTimeIfAsleep(uint32_t id) {
    if (!id) return std::nullopt;
    // "1234 (a name (with anything in it)) S 1 ...": the state comes after the last bracket.
    char text[256] = {};
    std::FILE* file = std::fopen(("/proc/self/task/" + std::to_string(id) + "/stat").c_str(), "r");
    if (!file) return std::nullopt;
    const size_t size = std::fread(text, 1, sizeof text - 1, file);
    std::fclose(file);
    const char* state = size ? std::strrchr(text, ')') : nullptr;
    if (!state || std::strlen(state) < 3 || (state[2] != 'S' && state[2] != 'D')) return std::nullopt;
    timespec t;   // the clock that pthread_getcpuclockid() gives for the thread with this number
    if (::clock_gettime(clockid_t((~id << 3) | 6u), &t) != 0) return std::nullopt;
    return double(t.tv_sec) + double(t.tv_nsec) * 1e-9;
}
#endif

} // namespace Hydrogen::Runtime
