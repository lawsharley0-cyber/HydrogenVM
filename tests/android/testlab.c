/* HydrogenVM Android Test Lab.
 *
 * A tiny armeabi-v7a library that HydrogenVM loads like a game's native code. Instead of a game,
 * it exports hvm_test_main(), which runs one check per bug class we've fixed in the Android layer
 * and prints "ok <name>" or "FAIL <name>: <why>" for each. The expected values come from Linux,
 * bionic and the JNI spec — never from HydrogenVM's own output — so a regression shows up here
 * before it shows up as a crashed game.
 *
 * Built by tools/android_testlab.py with plain clang (no NDK). */
#include "hvm_android.h"

static int failures;

static size_t len(const char* s) { size_t n = 0; while (s[n]) n++; return n; }
static void say(const char* s) { write(1, s, len(s)); }
static void num(long v) {
    char buf[16]; int i = 15; buf[i] = 0;
    unsigned long u = v < 0 ? -(unsigned long)v : (unsigned long)v;
    do { buf[--i] = '0' + u % 10; u /= 10; } while (u);
    if (v < 0) buf[--i] = '-';
    say(buf + i);
}
static void check(const char* name, int pass, const char* why, long got) {
    if (pass) { say("ok "); say(name); say("\n"); return; }
    failures++;
    say("FAIL "); say(name); say(": "); say(why); say(" (got "); num(got); say(")\n");
}

/* ---------------------------------------------------------------- signals --- */

static volatile int usr1_hits;
static void on_usr1(int sig) { if (sig == SIGUSR1) usr1_hits++; }

static void test_signal_numbers(void) {
    struct sigaction_t sa = {0}, old = {0};
    sa.handler = on_usr1;
    const int r = sigaction(SIGUSR1, &sa, &old);
    check("sigaction(SIGUSR1=10) installs", r == 0, "sigaction failed", r);
    usr1_hits = 0;
    raise(SIGUSR1);
    check("raise(10) runs the SIGUSR1 handler", usr1_hits == 1, "handler hits", usr1_hits);
}

/* A handler on a stack of its own, and what it changes in the thread it interrupted. */
struct own_stack { void* at; int flags; size_t size; };
extern int sigaltstack(const struct own_stack* to, struct own_stack* old);
static char other_stack[16384] __attribute__((aligned(16)));
static char* volatile handler_sp;
static volatile int handler_flags;
static void on_other_stack(int sig, void* info, void* context) {
    struct own_stack now = {0};
    (void)sig; (void)info;
    handler_sp = (char*)__builtin_frame_address(0);
    sigaltstack(0, &now);
    handler_flags = now.flags;
    if (now.flags == 1) ((unsigned*)context)[5 + 3 + 4] = 42;   /* r4, for the first raise: it may be in use in C */
    __asm__ volatile("vmov.f64 d5, #1.0" ::: "d5");
}
static void test_signal_stack(void) {
    struct own_stack mine = {other_stack, 0, sizeof other_stack}, old = {0}, small = {other_stack, 0, 100}, none = {0, 2, 0};
    sigaltstack(0, &old);
    check("a thread starts without a stack for signals", old.flags == 2, "flags", old.flags);
    check("a stack for signals can't be tiny", sigaltstack(&small, 0) == -1, "accepted", 0);
    const int set = sigaltstack(&mine, 0);
    sigaltstack(0, &old);
    check("sigaltstack is remembered", set == 0 && old.at == other_stack && old.size == sizeof other_stack && old.flags == 0, "flags", old.flags);
    struct sigaction_t sa = {0}, before = {0};
    sa.handler = (void (*)(int))on_other_stack;
    sa.flags = 4 | 0x08000000;   /* SA_SIGINFO | SA_ONSTACK */
    sigaction(SIGUSR1, &sa, &before);
    int changed;
    double kept;
    __asm__ volatile("mov r4, #1\n vmov.f64 d5, #2.0\n mov r0, %2\n bl raise\n mov %0, r4\n vmov.f64 %P1, d5" : "=r"(changed), "=w"(kept) : "I"(SIGUSR1)
                     : "r0", "r1", "r2", "r3", "r4", "r12", "lr", "cc", "memory", "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7");
    check("a handler runs on the stack it asked for", handler_sp > other_stack && handler_sp < other_stack + sizeof other_stack && handler_flags == 1, "flags", handler_flags);
    check("what a handler changes in the thread's registers holds", changed == 42, "r4", changed);
    check("a handler leaves the rest as it was", kept == 2.0, "d5", (long)kept);
    sa.flags = 4;
    sigaction(SIGUSR1, &sa, 0);
    raise(SIGUSR1);
    check("a handler that didn't ask stays on the thread's stack", handler_sp < other_stack || handler_sp >= other_stack + sizeof other_stack, "flags", handler_flags);
    check("the stack for signals can be taken away", sigaltstack(&none, &old) == 0 && old.at == other_stack && sigaltstack(0, &old) == 0 && old.flags == 2, "flags", old.flags);
    sigaction(SIGUSR1, &before, 0);
}

/* The kernel's own calls, as a program without a C library makes them (Go). */
extern long syscall(long number, ...);
extern char* getenv(const char* name);
extern char* strstr(const char* text, const char* part);
static void test_system_fonts(void);
static void test_kernel_calls(void) {
    unsigned act[5] = {(unsigned)(size_t)on_usr1, 0x10000000, 0, 0xFFFFFFFF, 0xFFFFFFFF}, old[5], all = 0;
    for (int sig = 1; sig <= 64; ++sig) all += syscall(174, sig, 0, old, 8) == 0;
    check("rt_sigaction knows all 64 signals", all == 64, "known", all);
    syscall(174, SIGUSR1, 0, old, 8);
    const int set = (int)syscall(174, SIGUSR1, act, 0, 8);
    usr1_hits = 0;
    raise(SIGUSR1);
    unsigned now[5] = {0};
    syscall(174, SIGUSR1, old, now, 8);
    check("rt_sigaction sets a handler, in the kernel's order", set == 0 && usr1_hits == 1 && now[0] == act[0] && now[1] == act[1] && now[3] == ~0u, "hits", usr1_hits);
    unsigned wanted[2] = {1u << (SIGUSR1 - 1), 0}, was[2] = {9, 9}, is[2] = {9, 9};
    syscall(175, 0, wanted, was, 8);
    syscall(175, 2, was, is, 8);
    check("rt_sigprocmask has sets of two words", is[0] == (was[0] | wanted[0]) && !was[1] && !is[1], "set", is[0]);
    unsigned cores[4] = {0};
    const int size = (int)syscall(242, 0, sizeof cores, cores);
    check("sched_getaffinity tells how much it wrote", size == 4 && (cores[0] & 1), "size", size);
    char random[16] = {0};
    int any = 0;
    const int given = (int)syscall(384, random, sizeof random, 0);
    for (int i = 0; i < 16; ++i) any |= random[i];
    check("getrandom fills what it is given", given == 16 && any, "given", given);
    const int file = (int)syscall(322, -100, "/tmp/hvm-kernel-calls", 0102 | 01000, 0600);
    long long at = -1;
    const int wrote = (int)syscall(4, file, "kernel", 6), moved = (int)syscall(140, file, 0, 2, &at, 0);
    check("files by the kernel's calls", file >= 0 && wrote == 6 && moved == 0 && at == 2 && syscall(6, file) == 0, "moved", moved);
    struct { int s, ns; } rest = {0, 1000000};
    check("a rest by the kernel's calls", syscall(162, &rest, 0) == 0 && syscall(265, 1, 0, &rest, 0) == 0, "failed", 0);
    unsigned long long limit[2] = {0};
    char where[64] = {0};
    const int limits = (int)syscall(369, 0, 7, 0, limit), length = (int)syscall(183, where, sizeof where);
    check("limits and the folder by the kernel's calls", limits == 0 && limit[0] == 1024 && limit[1] == 4096 && length == len(where) + 1 && where[0] == '/', "length", length);
    check("the kernel's calls give their error", syscall(33, "/there/is/no/such/file", 0) == -1 && errno == 2, "errno", errno);
    check("a call that isn't there says so", syscall(999) == -1, "answered", 0);
}

static void test_signal_mask(void) {
    sigset_t block = 1ul << (SIGUSR1 - 1), pending = 0, old = 0;
    usr1_hits = 0;
    sigprocmask(SIG_BLOCK, &block, &old);
    raise(SIGUSR1);
    check("blocked signal is held", usr1_hits == 0, "handler ran while blocked", usr1_hits);
    sigpending(&pending);
    check("sigpending reports it", (pending & block) != 0, "pending mask", (long)pending);
    sigprocmask(SIG_SETMASK, &old, 0);
    check("unblocking delivers it", usr1_hits == 1, "handler hits after unblock", usr1_hits);
}

static volatile int worker_ready, worker_done;
static void* worker(void* arg) {
    (void)arg;
    worker_ready = 1;
    for (int i = 0; i < 400 && !usr1_hits; i++) usleep(5000);
    worker_done = 1;
    return 0;
}

static void test_pthread_kill(void) {
    pthread_t t;
    usr1_hits = 0; worker_ready = 0; worker_done = 0;
    if (pthread_create(&t, 0, worker, 0) != 0) { check("pthread_kill", 0, "pthread_create failed", -1); return; }
    while (!worker_ready) usleep(1000);
    const int r = pthread_kill(t, SIGUSR1);
    pthread_join(t, 0);
    check("pthread_kill reaches another thread", r == 0 && usr1_hits == 1, "handler hits", usr1_hits);
}

/* ---------------------------------------------------------------- threads --- */

static void test_recursive_mutex(void) {
    pthread_mutexattr_t attr;
    pthread_mutex_t m;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);   /* 1 on Linux, 2 on Darwin */
    pthread_mutex_init(&m, &attr);
    const int a = pthread_mutex_lock(&m), b = pthread_mutex_lock(&m);
    check("recursive mutex (type 1) relocks", a == 0 && b == 0, "second lock", b);
    pthread_mutex_unlock(&m);
    pthread_mutex_unlock(&m);
    pthread_mutex_destroy(&m);

    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK);
    pthread_mutex_init(&m, &attr);
    pthread_mutex_lock(&m);
    const int c = pthread_mutex_lock(&m);
    check("errorcheck mutex (type 2) reports EDEADLK", c == EDEADLK, "second lock", c);
    pthread_mutex_unlock(&m);
    pthread_mutex_destroy(&m);
}

static int futex_word;
static void test_futex_timeout(void) {
    timespec_t ts = {0, 20 * 1000 * 1000};
    futex_word = 0;
    errno = 0;
    const long r = syscall(SYS_futex, &futex_word, FUTEX_WAIT, 0, &ts, 0, 0);
    check("futex wait times out with ETIMEDOUT", r == -1 && errno == ETIMEDOUT, "errno", errno);
    const long w = syscall(SYS_futex, &futex_word, FUTEX_WAKE, 1, 0, 0, 0);
    check("futex wake with no waiters returns 0", w == 0, "woken", w);
}

static void test_affinity(void) {
    unsigned long mask = 1;
    const long r = syscall(SYS_sched_setaffinity, 0, sizeof mask, &mask);
    check("sched_setaffinity succeeds", r == 0, "result", r);
}

/* ------------------------------------------------------------ /proc, cpu --- */

static int contains(const char* hay, int n, const char* needle) {
    const int m = (int)len(needle);
    for (int i = 0; i + m <= n; i++) {
        int j = 0;
        while (j < m && hay[i + j] == needle[j]) j++;
        if (j == m) return 1;
    }
    return 0;
}

static int slurp(const char* path, char* buf, int cap) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int total = 0;
    for (;;) {
        const int n = read(fd, buf + total, cap - 1 - total);
        if (n <= 0) break;
        total += n;
        if (total >= cap - 1) break;
    }
    close(fd);
    buf[total] = 0;
    return total;
}

static char text[16384];

static void test_proc(void) {
    check("/proc/self/maps exists", access("/proc/self/maps", F_OK) == 0, "access", errno);
    int n = slurp("/proc/self/maps", text, sizeof text);
    check("/proc/self/maps lists mappings", n > 0 && contains(text, n, "r-xp"), "bytes", n);
    n = slurp("/proc/cpuinfo", text, sizeof text);
    check("/proc/cpuinfo reports neon", n > 0 && contains(text, n, "neon"), "bytes", n);

    n = slurp("/proc/self/auxv", text, sizeof text);
    unsigned long hwcap = 0;
    for (int i = 0; i + 8 <= n; i += 8) {
        const unsigned long* pair = (const unsigned long*)(text + i);
        if (pair[0] == 16) hwcap = pair[1];       /* AT_HWCAP */
    }
    check("auxv AT_HWCAP has NEON (bit 12)", (hwcap & (1ul << 12)) != 0, "hwcap", (long)hwcap);
}

/* ----------------------------------------------------- self-modifying code --- */

static long cacheflush_svc(void* start, void* end) {
    register long r0 __asm__("r0") = (long)start;
    register long r1 __asm__("r1") = (long)end;
    register long r2 __asm__("r2") = 0;
    register long r7 __asm__("r7") = 0xf0002;    /* __ARM_NR_cacheflush */
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static void test_code_rewrite(void) {
    unsigned* code = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code == MAP_FAILED) { check("RWX mmap", 0, "mmap failed", errno); return; }
    typedef int (*fn)(void);
    code[0] = 0xe3a00007;   /* mov r0, #7 */
    code[1] = 0xe12fff1e;   /* bx lr */
    cacheflush_svc(code, code + 2);
    const int first = ((fn)code)();
    code[0] = 0xe3a00009;   /* mov r0, #9 */
    const long r = cacheflush_svc(code, code + 2);
    const int second = ((fn)code)();
    check("generated code runs", first == 7, "first call", first);
    check("cacheflush returns 0", r == 0, "result", r);
    check("rewritten code runs the new version", second == 9, "second call", second);
    munmap(code, 4096);
}

/* -------------------------------------------------------------------- JNI --- */

static void test_jni(JNIEnv* env) {
    typedef void* (*FindClass)(JNIEnv*, const char*);
    typedef jmethodID (*GetStaticMethodID)(JNIEnv*, void*, const char*, const char*);
    typedef jobject (*CallStaticObjectA)(JNIEnv*, void*, jmethodID, const jvalue*);
    typedef int (*ExceptionCheck)(JNIEnv*);
    typedef void (*ExceptionClear)(JNIEnv*);
    typedef jobject (*ToReflected)(JNIEnv*, void*, jmethodID, int);
    typedef jmethodID (*FromReflected)(JNIEnv*, jobject);
    typedef jobject (*NewDirect)(JNIEnv*, void*, long long);
    typedef void* (*DirectAddress)(JNIEnv*, jobject);
    typedef long long (*DirectCapacity)(JNIEnv*, jobject);

    /* A game's own Java plugin class (ads, analytics, store) that HydrogenVM has never heard of. */
    void* plugin = JNI_FN(env, JNI_FindClass, FindClass)(env, "com/hvmtest/SomePlugin");
    check("FindClass of an unknown plugin class", plugin != 0, "class", (long)plugin);
    jmethodID make = JNI_FN(env, JNI_GetStaticMethodID, GetStaticMethodID)(
        env, plugin, "instance", "()Lcom/hvmtest/SomePlugin;");
    check("GetStaticMethodID on the plugin", make != 0, "method id", (long)make);
    jobject obj = make ? JNI_FN(env, JNI_CallStaticObjectMethodA, CallStaticObjectA)(env, plugin, make, 0) : 0;
    const int threw = JNI_FN(env, JNI_ExceptionCheck, ExceptionCheck)(env);
    if (threw) JNI_FN(env, JNI_ExceptionClear, ExceptionClear)(env);
    check("plugin call returns an object, no exception", obj != 0 && !threw, "threw", threw);

    if (make) {
        jobject reflected = JNI_FN(env, JNI_ToReflectedMethod, ToReflected)(env, plugin, make, 1);
        jmethodID back = reflected ? JNI_FN(env, JNI_FromReflectedMethod, FromReflected)(env, reflected) : 0;
        check("ToReflectedMethod/FromReflectedMethod round-trip", back == make, "id", (long)back);
    }

    static char buffer[256];
    jobject direct = JNI_FN(env, JNI_NewDirectByteBuffer, NewDirect)(env, buffer, sizeof buffer);
    void* addr = direct ? JNI_FN(env, JNI_GetDirectBufferAddress, DirectAddress)(env, direct) : 0;
    long long cap = direct ? JNI_FN(env, JNI_GetDirectBufferCapacity, DirectCapacity)(env, direct) : -1;
    check("direct buffer keeps its address", addr == buffer, "address", (long)addr);
    check("direct buffer keeps its capacity", cap == (long long)sizeof buffer, "capacity", (long)cap);

    /* LÖVE asks its activity, which it gets from SDL, how many pixels a point is: 0 would hide every letter. */
    void* sdl = JNI_FN(env, JNI_FindClass, FindClass)(env, "org/libsdl/app/SDLActivity");
    jobject activity = JNI_FN(env, JNI_CallStaticObjectMethodA, CallStaticObjectA)(env, sdl,
        JNI_FN(env, JNI_GetStaticMethodID, GetStaticMethodID)(env, sdl, "getContext", "()Landroid/app/Activity;"), 0);
    jobject itsClass = JNI_FN(env, JNI_GetObjectClass, jobject (*)(JNIEnv*, jobject))(env, activity);
    jmethodID scale = JNI_FN(env, JNI_GetMethodID, GetStaticMethodID)(env, itsClass, "getDPIScale", "()F");
    const float points = JNI_FN(env, JNI_CallFloatMethodA, float (*)(JNIEnv*, jobject, jmethodID, const jvalue*))(env, activity, scale, 0);
    check("SDL's activity knows the screen's scale", points == 1.0f, "times 100", (long)(points * 100));
}

/* ----------------------------------------------------------- bionic & NDK --- */

static int streq(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void test_bionic_gaps(void) {
    float sf = -1.0f, cf = -1.0f;
    sincosf(0.0f, &sf, &cf);
    check("sincosf(0) writes sin=0, cos=1", sf == 0.0f && cf == 1.0f, "cos*100", (long)(cf * 100.0f));

    double sd = -1.0, cd = -1.0;
    sincos(0.0, &sd, &cd);
    check("sincos(0) writes sin=0, cos=1", sd == 0.0 && cd == 1.0, "cos*100", (long)(cd * 100.0));

    const char* hello = "hello";
    check("__strlen_chk returns string length", __strlen_chk(hello, 16) == 5, "len", (long)__strlen_chk(hello, 16));
    check("__strchr_chk finds first match", __strchr_chk(hello, 'l', 16) == hello + 2, "offset",
          (long)(__strchr_chk(hello, 'l', 16) - hello));
    check("__strrchr_chk finds last match", __strrchr_chk(hello, 'l', 16) == hello + 3, "offset",
          (long)(__strrchr_chk(hello, 'l', 16) - hello));

    unsigned long fdset[32];
    for (int i = 0; i < 32; i++) fdset[i] = 0;
    __FD_SET_chk(5, fdset, sizeof fdset);
    check("__FD_SET_chk / __FD_ISSET_chk tracks fd bit",
          __FD_ISSET_chk(5, fdset, sizeof fdset) != 0 && __FD_ISSET_chk(4, fdset, sizeof fdset) == 0,
          "isset(5)", __FD_ISSET_chk(5, fdset, sizeof fdset));

    const int fd = __open_2("/proc/cpuinfo", O_RDONLY);
    char buf[64];
    const ssize_t nr = fd >= 0 ? __read_chk(fd, buf, 32, sizeof buf) : -1;
    if (fd >= 0) close(fd);
    check("__open_2 + __read_chk reads file bytes", nr > 0, "bytes", nr);

    char* end = 0;
    const long long imax = strtoimax("-1234567890123", &end, 10);
    check("strtoimax parses signed 64-bit decimal", imax == -1234567890123LL && end && *end == 0, "low", (long)imax);
    const unsigned long long umax = strtoumax("0xffffffff00000001", &end, 16);
    check("strtoumax parses unsigned 64-bit hex", umax == 0xffffffff00000001ULL && end && *end == 0, "low", (long)umax);

    struct dirent_t** namelist = 0;
    const int count = scandir(".", &namelist, 0, alphasort);
    int dot_idx = -1, dotdot_idx = -1, sorted = 1;
    for (int i = 0; i < count && namelist; i++) {
        if (namelist[i]) {
            if (streq(namelist[i]->d_name, ".")) dot_idx = i;
            if (streq(namelist[i]->d_name, "..")) dotdot_idx = i;
            if (i > 0 && namelist[i - 1] && alphasort((const struct dirent_t**)&namelist[i - 1],
                                                      (const struct dirent_t**)&namelist[i]) > 0)
                sorted = 0;
        }
    }
    for (int i = 0; i < count && namelist; i++) if (namelist[i]) free(namelist[i]);
    if (namelist) free(namelist);
    check("scandir + alphasort lists directory entries in order",
          count >= 2 && dot_idx >= 0 && dotdot_idx > dot_idx && sorted, "count", count);

    unsigned char rnd[32];
    for (int i = 0; i < 32; i++) rnd[i] = 0;
    const int ge_ok = getentropy(rnd, sizeof rnd);
    int nonzero = 0;
    for (int i = 0; i < 32; i++) if (rnd[i] != 0) nonzero++;
    errno = 0;
    const int ge_big = getentropy(rnd, 257);
    const int ge_err = errno;
    check("getentropy(32) fills buffer and >256 sets EIO",
          ge_ok == 0 && nonzero > 0 && ge_big == -1 && ge_err == EIO, "errno", ge_err);

    void* sl_rec = dlsym(RTLD_DEFAULT, "SL_IID_RECORD");
    check("SL_IID_RECORD OpenSL ES symbol resolves", sl_rec != 0, "ptr", (long)sl_rec);

    struct { unsigned env; unsigned canary[3]; } fenv_frame = {0, {0xDEADBEEFu, 0xCAFEBABEu, 0x12345678u}};
    const int fh = feholdexcept(&fenv_frame.env);
    const int fs = fesetenv((const unsigned*)-1);
    check("feholdexcept/fesetenv use 4-byte Bionic fenv_t and accept FE_DFL_ENV (-1)",
          fh == 0 && fs == 0 && fenv_frame.canary[0] == 0xDEADBEEFu &&
              fenv_frame.canary[1] == 0xCAFEBABEu && fenv_frame.canary[2] == 0x12345678u,
          "canary0", (long)fenv_frame.canary[0]);

    /* Linux ARMv7 kuser helpers at [vectors] (0xFFFF0000..0xFFFF0FFF). */
    const unsigned kuser_ver = *(const volatile unsigned*)0xFFFF0FFCu;
    typedef void (*kuser_dmb_fn)(void);
    typedef int (*kuser_cmpxchg_fn)(int oldval, int newval, volatile int* ptr);
    ((kuser_dmb_fn)0xFFFF0FA0u)();
    volatile int kuser_slot = 41;
    const int cas_ok = ((kuser_cmpxchg_fn)0xFFFF0FC0u)(41, 42, &kuser_slot);
    const int cas_fail = ((kuser_cmpxchg_fn)0xFFFF0FC0u)(41, 99, &kuser_slot);
    check("Linux ARMv7 kuser helpers (version, dmb, cmpxchg)",
          kuser_ver >= 3 && cas_ok == 0 && cas_fail != 0 && kuser_slot == 42,
          "slot", kuser_slot);
}

/* --------------------------------------------------------------- audio --- */

#ifndef O_WRONLY
#define O_WRONLY 1
#define O_CREAT 0x40
#define O_TRUNC 0x200
#endif

static void write_u16(unsigned char* p, unsigned short v) { p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; }
static void write_u32(unsigned char* p, unsigned int v) {
    p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = (v >> 24) & 0xff;
}

static int write_test_wav(const char* path) {
    unsigned char hdr[44] = {0};
    const unsigned int frames = 4410;
    const unsigned int dataBytes = frames * 2;
    hdr[0]='R'; hdr[1]='I'; hdr[2]='F'; hdr[3]='F';
    write_u32(hdr + 4, 36 + dataBytes);
    hdr[8]='W'; hdr[9]='A'; hdr[10]='V'; hdr[11]='E';
    hdr[12]='f'; hdr[13]='m'; hdr[14]='t'; hdr[15]=' ';
    write_u32(hdr + 16, 16);
    write_u16(hdr + 20, 1); /* PCM */
    write_u16(hdr + 22, 1); /* mono */
    write_u32(hdr + 24, 44100);
    write_u32(hdr + 28, 44100 * 2);
    write_u16(hdr + 32, 2);
    write_u16(hdr + 34, 16);
    hdr[36]='d'; hdr[37]='a'; hdr[38]='t'; hdr[39]='a';
    write_u32(hdr + 40, dataBytes);
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    write(fd, hdr, 44);
    short pcm[256];
    for (int i = 0; i < 256; i++) pcm[i] = (i & 16) ? 12000 : -12000;
    unsigned int rem = frames;
    while (rem > 0) {
        const unsigned int chunk = rem > 256 ? 256 : rem;
        write(fd, pcm, chunk * 2);
        rem -= chunk;
    }
    close(fd);
    return 0;
}

static void test_audio_apis(JNIEnv* env) {
    const char* wavPath = "/tmp/testlab_tone.wav";
    const int w_ok = write_test_wav(wavPath);
    check("test WAV file created", w_ok == 0, "open/write failed", w_ok);

    jobject (*find_cls)(JNIEnv*, const char*) = JNI_FN(env, JNI_FindClass, jobject (*)(JNIEnv*, const char*));
    jmethodID (*get_mid)(JNIEnv*, jobject, const char*, const char*) = JNI_FN(env, JNI_GetMethodID, jmethodID (*)(JNIEnv*, jobject, const char*, const char*));
    jobject (*new_obj)(JNIEnv*, jobject, jmethodID, const jvalue*) = JNI_FN(env, JNI_NewObjectA, jobject (*)(JNIEnv*, jobject, jmethodID, const jvalue*));
    void (*call_void)(JNIEnv*, jobject, jmethodID, const jvalue*) = JNI_FN(env, JNI_CallVoidMethodA, void (*)(JNIEnv*, jobject, jmethodID, const jvalue*));
    int (*call_int)(JNIEnv*, jobject, jmethodID, const jvalue*) = JNI_FN(env, JNI_CallIntMethodA, int (*)(JNIEnv*, jobject, jmethodID, const jvalue*));
    int (*call_bool)(JNIEnv*, jobject, jmethodID, const jvalue*) = JNI_FN(env, JNI_CallBooleanMethodA, int (*)(JNIEnv*, jobject, jmethodID, const jvalue*));
    jobject (*new_str)(JNIEnv*, const char*) = JNI_FN(env, JNI_NewStringUTF, jobject (*)(JNIEnv*, const char*));

    /* MediaPlayer */
    jobject mpCls = find_cls(env, "android/media/MediaPlayer");
    jobject mp = new_obj(env, mpCls, get_mid(env, mpCls, "<init>", "()V"), 0);
    jvalue pathArg = {.l = new_str(env, wavPath)};
    call_void(env, mp, get_mid(env, mpCls, "setDataSource", "(Ljava/lang/String;)V"), &pathArg);
    call_void(env, mp, get_mid(env, mpCls, "prepare", "()V"), 0);
    const int dur = call_int(env, mp, get_mid(env, mpCls, "getDuration", "()I"), 0);
    call_void(env, mp, get_mid(env, mpCls, "start", "()V"), 0);
    const int playing = call_bool(env, mp, get_mid(env, mpCls, "isPlaying", "()Z"), 0);
    jvalue seekArg = {.i = 50};
    call_void(env, mp, get_mid(env, mpCls, "seekTo", "(I)V"), &seekArg);
    const int pos = call_int(env, mp, get_mid(env, mpCls, "getCurrentPosition", "()I"), 0);
    call_void(env, mp, get_mid(env, mpCls, "stop", "()V"), 0);
    call_void(env, mp, get_mid(env, mpCls, "release", "()V"), 0);
    check("MediaPlayer loads 100ms WAV, plays, and seeks",
          mp != 0 && dur >= 90 && dur <= 110 && playing == 1 && pos >= 40, "dur", dur);

    /* SoundPool */
    jobject spCls = find_cls(env, "android/media/SoundPool");
    jvalue spInit[3] = {{.i = 4}, {.i = 3}, {.i = 0}};
    jobject sp = new_obj(env, spCls, get_mid(env, spCls, "<init>", "(III)V"), spInit);
    jvalue loadArgs[2] = {{.l = new_str(env, wavPath)}, {.i = 1}};
    const int sndId = call_int(env, sp, get_mid(env, spCls, "load", "(Ljava/lang/String;I)I"), loadArgs);
    jvalue playArgs[6] = {{.i = sndId}, {.f = 1.0f}, {.f = 1.0f}, {.i = 1}, {.i = 0}, {.f = 1.0f}};
    const int streamId = call_int(env, sp, get_mid(env, spCls, "play", "(IFFIIF)I"), playArgs);
    jvalue stopArg = {.i = streamId};
    call_void(env, sp, get_mid(env, spCls, "stop", "(I)V"), &stopArg);
    jvalue unloadArg = {.i = sndId};
    const int unloaded = call_bool(env, sp, get_mid(env, spCls, "unload", "(I)Z"), &unloadArg);
    call_void(env, sp, get_mid(env, spCls, "release", "()V"), 0);
    check("SoundPool loads, plays, stops, and unloads WAV",
          sndId > 0 && streamId > 0 && unloaded == 1, "sndId", sndId);

    /* AAudio */
    int (*aa_create)(void**) = (int (*)(void**))dlsym(RTLD_DEFAULT, "AAudio_createStreamBuilder");
    void (*aa_rate)(void*, int) = (void (*)(void*, int))dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setSampleRate");
    void (*aa_ch)(void*, int) = (void (*)(void*, int))dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setChannelCount");
    void (*aa_fmt)(void*, int) = (void (*)(void*, int))dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setFormat");
    int (*aa_open)(void*, void**) = (int (*)(void*, void**))dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_openStream");
    int (*aa_del)(void*) = (int (*)(void*))dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_delete");
    int (*aa_start)(void*) = (int (*)(void*))dlsym(RTLD_DEFAULT, "AAudioStream_requestStart");
    int (*aa_stop)(void*) = (int (*)(void*))dlsym(RTLD_DEFAULT, "AAudioStream_requestStop");
    int (*aa_close)(void*) = (int (*)(void*))dlsym(RTLD_DEFAULT, "AAudioStream_close");
    int (*aa_state)(void*) = (int (*)(void*))dlsym(RTLD_DEFAULT, "AAudioStream_getState");
    int (*aa_get_rate)(void*) = (int (*)(void*))dlsym(RTLD_DEFAULT, "AAudioStream_getSampleRate");
    int (*aa_write)(void*, const void*, int, long long) = (int (*)(void*, const void*, int, long long))dlsym(RTLD_DEFAULT, "AAudioStream_write");
    long long (*aa_written)(void*) = (long long (*)(void*))dlsym(RTLD_DEFAULT, "AAudioStream_getFramesWritten");
    void* builder = 0;
    void* stream = 0;
    int aa_ok = 0;
    if (aa_create && aa_open && aa_create(&builder) == 0 && builder) {
        if (aa_rate) aa_rate(builder, 44100);
        if (aa_ch) aa_ch(builder, 2);
        if (aa_fmt) aa_fmt(builder, 1);
        if (aa_open(builder, &stream) == 0 && stream) {
            aa_start(stream);
            short frames[256 * 2];
            for (int i = 0; i < 256 * 2; i++) frames[i] = 1000;
            const int w = aa_write(stream, frames, 256, 0);
            aa_ok = aa_state(stream) == 3 && aa_get_rate(stream) == 44100 && w == 256 && aa_written(stream) == 256;
            aa_stop(stream);
            aa_close(stream);
        }
        if (aa_del) aa_del(builder);
    }
    check("AAudio builder/stream opens, starts, writes 256 frames, and closes", aa_ok, "ok", aa_ok);
}

/* ------------------------------------------------------------------- main --- */

static void test_phase_b3(void);

/* ------------------------------------------------------------------ soinfo --- */

/* Android before 7 returns the linker's soinfo from dlopen. Some games ship their own copy of
   the linker (Subway Surfers 1.13) and resolve imports by walking a system library's ELF hash
   table through it: name[128] at 0, base at 0x8c, strtab 0xac, symtab 0xb0, nbucket 0xb4,
   nchain 0xb8, bucket 0xbc, chain 0xc0. Expected values: the ELF hash and layout from the
   System V ABI and bionic's linker.h; strlen("hello") is 5. */
void* dlopen(const char*, int);
typedef struct { unsigned st_name, st_value, st_size; unsigned char st_info, st_other; unsigned short st_shndx; } sym32;
static unsigned elf_hash(const char* s) {
    unsigned h = 0, g;
    while (*s) { h = (h << 4) + (unsigned char)*s++; g = h & 0xf0000000u; h ^= g; h ^= g >> 24; }
    return h;
}
static int same(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
/* Freestanding ARMv7-A code without hardware divide calls the RTABI helpers for / and %;
   bionic's libc.so exports them. Expected values are worked out by hand. */
static void test_aeabi_div(void) {
    volatile unsigned u = 100, ud = 7;
    volatile int s = -100, sd = 7;
    volatile unsigned long long ul = 10000000000ull, uld = 3;
    volatile long long sl = -10000000000ll, sld = 7;
    check("__aeabi_uidivmod: 100 / 7 = 14 remainder 2", u / ud == 14 && u % ud == 2, "quotient", (long)(u / ud));
    check("__aeabi_idivmod: -100 / 7 = -14 remainder -2", s / sd == -14 && s % sd == -2, "quotient", (long)(s / sd));
    check("__aeabi_uldivmod: 10000000000 / 3 = 3333333333 remainder 1",
          ul / uld == 3333333333ull && ul % uld == 1, "low quotient", (long)(unsigned)(ul / uld));
    check("__aeabi_ldivmod: -10000000000 / 7 = -1428571428 remainder -4",
          sl / sld == -1428571428ll && sl % sld == -4, "low quotient", (long)(sl / sld));
}

/* bionic's math.h (from FreeBSD) numbers the classes as bits: FP_INFINITE 0x01, FP_NAN 0x02,
   FP_NORMAL 0x04, FP_SUBNORMAL 0x08, FP_ZERO 0x10, unlike Darwin's 1..5. PhysX in Unity 4 tests
   `__fpclassifyf(x) & 3` for "not finite"; with Darwin's FP_ZERO (3) every zero failed. */
int __fpclassifyf(float);
int __fpclassifyd(double);
static void test_fpclassify(void) {
    volatile float zero = 0.0f, one = 1.0f, tiny = 1e-40f, huge = 3e38f;
    volatile float inf = huge * 10.0f, nan = inf - inf;
    volatile double dzero = 0.0, done = 1.0;
    check("bionic __fpclassifyf: zero 0x10, normal 0x04, subnormal 0x08, infinite 0x01, NaN 0x02",
          __fpclassifyf(zero) == 0x10 && __fpclassifyf(one) == 0x04 && __fpclassifyf(tiny) == 0x08 &&
          __fpclassifyf(inf) == 0x01 && __fpclassifyf(nan) == 0x02, "zero", __fpclassifyf(zero));
    check("bionic __fpclassifyd: zero 0x10, normal 0x04", __fpclassifyd(dzero) == 0x10 && __fpclassifyd(done) == 0x04,
          "zero", __fpclassifyd(dzero));
}

static void test_soinfo(void) {
    const unsigned char* si = dlopen("libc.so", 0);
    const unsigned u = (unsigned)si;
    const int pointer = u >= 0x100000u && (u & 3) == 0;
    check("dlopen of a system library returns a bionic soinfo", pointer, "handle", (long)u);
    if (!pointer) return;
    const unsigned* w = (const unsigned*)si;
    const unsigned base = w[0x8c / 4];
    const char* strtab = (const char*)w[0xac / 4];
    const sym32* symtab = (const sym32*)w[0xb0 / 4];
    const unsigned nbucket = w[0xb4 / 4], nchain = w[0xb8 / 4];
    const unsigned* bucket = (const unsigned*)w[0xbc / 4];
    const unsigned* chain = (const unsigned*)w[0xc0 / 4];
    const sym32* found = 0;
    if (nbucket && nchain && bucket && chain && symtab && strtab)
        for (unsigned n = bucket[elf_hash("strlen") % nbucket]; n && n < nchain; n = chain[n])
            if (same(strtab + symtab[n].st_name, "strlen") && symtab[n].st_shndx != 0) { found = &symtab[n]; break; }
    size_t (*fn)(const char*) = found ? (size_t (*)(const char*))(base + found->st_value) : 0;
    check("soinfo names its library and its hash table finds strlen", same((const char*)si, "libc.so") && fn,
          "symbol", (long)(found ? found->st_value : 0));
    check("a symbol found through soinfo is callable and matches dlsym on the same handle",
          fn && fn("hello") == 5 && (void*)fn == dlsym((void*)si, "strlen"), "address", (long)(unsigned)fn);
}

int hvm_test_main(JNIEnv* env, void* vm) {
    (void)vm;
    say("HydrogenVM Android Test Lab\n");
    test_signal_numbers();
    test_signal_stack();
    test_kernel_calls();
    test_system_fonts();
    test_signal_mask();
    test_pthread_kill();
    test_recursive_mutex();
    test_futex_timeout();
    test_affinity();
    test_proc();
    test_code_rewrite();
    test_jni(env);
    test_bionic_gaps();
    test_phase_b3();
    test_audio_apis(env);
    test_aeabi_div();
    test_fpclassify();
    test_soinfo();
    say("done: "); num(failures); say(" failure(s)\n");
    return failures;
}

/* Linux socket(2), ip(7), ipv6(7) and bionic netdb.h. The byte arrays are in network order. */
static void test_b3_sockets(void) {
    enum { inet = 2, inet6 = 10, stream = 1, dgram = 2, nonblock = 0x800, cloexec = 0x80000 };
    struct b3_sockaddr loop = {inet, {0, 0, 127, 0, 0, 1}};
    unsigned length = sizeof loop;
    const int listener = socket(inet, stream | cloexec, 0);
    const int client = socket(inet, stream, 0);
    const int reuse = 1;
    int value = 0;
    unsigned optlen = sizeof value;
    check("socket Linux SOL_SOCKET, SO_REUSEADDR, SOCK_CLOEXEC",
          listener >= 0 && fcntl(listener, 1, 0) == 1 &&
          setsockopt(listener, 1, 2, &reuse, sizeof reuse) == 0 &&
          getsockopt(listener, 1, 2, &value, &optlen) == 0 && value == 1 &&
          optlen == sizeof value, "errno", errno);
    const int connected = listener >= 0 && client >= 0 &&
        bind(listener, &loop, sizeof loop) == 0 && listen(listener, 1) == 0 &&
        getsockname(listener, &loop, &length) == 0 && loop.family == inet &&
        length == sizeof loop && (loop.bytes[0] || loop.bytes[1]) &&
        connect(client, &loop, length) == 0;
    const int server = connected ? accept4(listener, 0, 0, nonblock | cloexec) : -1;
    check("IPv4 loopback TCP and accept4 descriptor flags",
          server >= 0 && fcntl(server, 1, 0) == 1 && (fcntl(server, 3, 0) & nonblock),
          "errno", errno);
    char data = 0;
    check("MSG_PEEK preserves a byte and MSG_DONTWAIT returns Linux EAGAIN",
          server >= 0 && send(client, "Q", 1, 0x4000) == 1 &&
          recv(server, &data, 1, 2) == 1 && data == 'Q' &&
          recv(server, &data, 1, 0) == 1 && data == 'Q' &&
          recv(server, &data, 1, 0x40) == -1 && errno == 11, "errno", errno);
    if (server >= 0) close(server);
    if (client >= 0) close(client);
    if (listener >= 0) close(listener);

    struct b3_sockaddr external = {inet, {0, 9, 192, 0, 2, 1}};
    const int udp = socket(inet, dgram | nonblock, 0);
    check("offline IPv4 connect and sendto return ENETUNREACH",
          udp >= 0 && connect(udp, &external, sizeof external) == -1 && errno == 101 &&
          sendto(udp, "Q", 1, 0, &external, sizeof external) == -1 && errno == 101,
          "errno", errno);
    if (udp >= 0) close(udp);

    struct b3_sockaddr6 ipv6 = {inet6, {0}};
    ipv6.port_flow_addr_scope[21] = 1; /* ::1 */
    const int udp6 = socket(inet6, dgram, 0);
    length = sizeof ipv6;
    check("IPv6 loopback uses the 28-byte Linux sockaddr_in6",
          udp6 >= 0 && bind(udp6, &ipv6, sizeof ipv6) == 0 &&
          getsockname(udp6, &ipv6, &length) == 0 && length == sizeof ipv6 &&
          ipv6.family == inet6 && ipv6.port_flow_addr_scope[21] == 1, "errno", errno);
    if (udp6 >= 0) close(udp6);

    struct b3_addrinfo hints = {.flags = 4 | 8, .family = inet6, .type = stream};
    struct b3_addrinfo* result = 0;
    int rc = getaddrinfo("::1", "80", &hints, &result);
    check("bionic numeric getaddrinfo places ai_addr after ai_canonname",
          rc == 0 && result && result->addr && !result->canonname &&
          result->family == inet6 && result->addrlen == sizeof ipv6 &&
          result->addr->family == inet6 && result->addr->bytes[1] == 80,
          "EAI", rc);
    if (result) freeaddrinfo(result);
    result = 0;
    rc = getaddrinfo("invalid.test", "80", &hints, &result);
    check("AI_NUMERICHOST failure returns bionic EAI_NONAME (8)", rc == 8 && !result, "EAI", rc);
    rc = getaddrinfo("::1", "http", &hints, &result);
    check("bionic AI_NUMERICSERV value 8 rejects a named service", rc == 8 && !result, "EAI", rc);
}

/* Linux eventfd(2), timerfd_create(2), pipe2(2), poll(2), epoll_ctl(2). */
static void test_b3_descriptors(void) {
    enum { nonblock = 0x800, cloexec = 0x80000, readable = 1, edge_oneshot = 0xc0000000u };
    const int counter = eventfd(2, nonblock | cloexec | 1);
    unsigned long long value = 0;
    check("eventfd semaphore returns one per read and EAGAIN at zero",
          counter >= 0 && fcntl(counter, 1, 0) == 1 &&
          read(counter, &value, 8) == 8 && value == 1 &&
          read(counter, &value, 8) == 8 && value == 1 &&
          read(counter, &value, 8) == -1 && errno == 11, "errno", errno);
    value = 7;
    check("eventfd write updates poll readability", counter >= 0 && write(counter, &value, 8) == 8 &&
          poll(&(struct b3_pollfd){counter, readable, 0}, 1, 0) == 1, "errno", errno);

    int ends[2] = {-1, -1};
    const int made_pipe = pipe2(ends, nonblock | cloexec);
    const int queue = epoll_create1(cloexec);
    struct b3_epoll_event event = {readable | edge_oneshot, 0x0123456789abcdefULL};
    struct { struct b3_epoll_event event; unsigned tail; } seen = {{0, 0}, 0x11223344};
    check("pipe2 descriptors inherit both requested flags",
          made_pipe == 0 && fcntl(ends[0], 1, 0) == 1 && (fcntl(ends[1], 3, 0) & nonblock),
          "errno", errno);
    check("epoll ARM EABI payload and EPOLLONESHOT disable/rearm",
          queue >= 0 && made_pipe == 0 && epoll_ctl(queue, 1, ends[0], &event) == 0 &&
          write(ends[1], "x", 1) == 1 && epoll_wait(queue, &seen.event, 1, 100) == 1 &&
          seen.event.events == readable && seen.event.data == event.data && seen.tail == 0x11223344 &&
          epoll_wait(queue, &seen.event, 1, 0) == 0 &&
          epoll_ctl(queue, 3, ends[0], &event) == 0 && epoll_wait(queue, &seen.event, 1, 100) == 1,
          "errno", errno);
    if (counter >= 0) close(counter);
    if (queue >= 0) close(queue);
    if (made_pipe == 0) { close(ends[0]); close(ends[1]); }

    const int timer = timerfd_create(1, nonblock);
    struct b3_itimerspec spec = {{0, 0}, {0, 10000000}}, remaining = {{-1,-1},{-1,-1}};
    struct b3_pollfd poll_timer = {timer, readable, 0};
    check("timerfd one-shot awakens poll and reports one expiration",
          timer >= 0 && timerfd_settime(timer, 0, &spec, 0) == 0 &&
          timerfd_gettime(timer, &remaining) == 0 && remaining.interval.tv_sec == 0 &&
          remaining.interval.tv_nsec == 0 &&
          poll(&poll_timer, 1, 300) == 1 && poll_timer.revents == readable &&
          read(timer, &value, 8) == 8 && value == 1 &&
          timerfd_gettime(timer, &remaining) == 0 && remaining.value.tv_sec == 0 &&
          remaining.value.tv_nsec == 0, "errno", errno);
    if (timer >= 0) close(timer);
}

/* POSIX positional I/O and Linux mmap(2), mmap2(2), sendfile(2). */
static void test_b3_files(void) {
    const char* path = "/tmp/b3-positional.tmp";
    const int fd = open(path, 2 | 0x40 | 0x200, 0600);
    check("open Android scratch file for positional I/O", fd >= 0, "errno", errno);
    if (fd < 0) return;
    const long long sparse = 0x100000008LL;
    char low = 0, high = 0;
    check("pread/pwrite and aligned 64-bit offsets preserve the descriptor position",
          lseek(fd, 3, 0) == 3 && pwrite(fd, "A", 1, 4096) == 1 &&
          pwrite64(fd, "B", 1, sparse) == 1 && pread(fd, &low, 1, 4096) == 1 &&
          pread64(fd, &high, 1, sparse) == 1 && low == 'A' && high == 'B' &&
          lseek(fd, 0, 1) == 3, "errno", errno);
    char* private_page = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 4096);
    if (private_page != MAP_FAILED) private_page[0] = 'Z';
    check("MAP_PRIVATE writes are isolated and mmap offset selects a file page",
          private_page != MAP_FAILED && private_page[0] == 'Z' &&
          pread(fd, &low, 1, 4096) == 1 && low == 'A', "errno", errno);
    if (private_page != MAP_FAILED) munmap(private_page, 4096);
    char* readonly = (char*)syscall(192, 0, 4096, PROT_READ, MAP_PRIVATE, fd, 1);
    check("ARM mmap2 takes a 4096-byte page index",
          readonly != MAP_FAILED && readonly[0] == 'A' && munmap(readonly, 4096) == 0, "errno", errno);

    int ends[2];
    if (pipe2(ends, 0) == 0) {
        off_t offset = 4096;
        check("sendfile updates its offset pointer while leaving input position unchanged",
              sendfile(ends[1], fd, &offset, 1) == 1 && offset == 4097 &&
              read(ends[0], &low, 1) == 1 && low == 'A' && lseek(fd, 0, 1) == 3, "errno", errno);
        close(ends[0]);
        close(ends[1]);
    } else {
        check("sendfile pipe setup", 0, "errno", errno);
    }
    close(fd);
    unlink(path);
}

/* Names from a folder's descriptor, as Flutter's engine opens its files. */
static void test_folder_descriptors(void) {
    const int here = open("/tmp", 0x4000); /* O_DIRECTORY */
    const int made = mkdirat(here, "hvm-at", 0700);
    const int folder = openat(here, "hvm-at", 0x4000);
    const int file = openat(folder, "leaf", 2 | 0x40, 0600);
    check("mkdirat and openat start at a folder's descriptor", here >= 0 && (made == 0 || errno == 17) && folder >= 0 && file >= 0, "errno", errno);
    check("faccessat finds the file there and not beside it",
          faccessat(folder, "leaf", 0, 0) == 0 && faccessat(here, "leaf", 0, 0) == -1 && errno == 2 && faccessat(-100, "/tmp/hvm-at/leaf", 0, 0) == 0, "errno", errno);
    void* all = fdopendir(folder);
    int seen = 0;
    for (const char* entry; all && (entry = (const char*)readdir(all));) seen += strcmp(entry + 19, "leaf") == 0; /* d_name */
    check("fdopendir lists the folder of a descriptor", seen == 1, "seen", seen);
    if (all) closedir(all);
    if (file >= 0) close(file);
    if (here >= 0) close(here);
    unlink("/tmp/hvm-at/leaf");
    rmdir("/tmp/hvm-at");
}

/* What bionic's structs look like: each call may write only as much as they hold. */
extern int uname(void* names);
extern void* memset(void* to, int byte, size_t n);
extern int fclose(void* file);
extern int getrlimit(int what, void* limit);
extern void* getpwuid(int user);
extern int getpwuid_r(int user, void* to, char* text, size_t size, void** result);
extern int getuid(void);
extern int sched_getscheduler(int pid);
extern int sched_get_priority_max(int plan);
extern long syscall(long number, ...);
extern int gettid(void);
extern void* funopen(const void* cookie, int (*read)(void*, char*, int), int (*write)(void*, const char*, int), long (*seek)(void*, long, int), int (*close)(void*));
extern int fseek(void* file, long to, int from);
extern char* fgets(char* to, int size, void* file);
struct own_text { const char* text; long at, size; int closed; };
static int own_read(void* self, char* to, int n) {
    struct own_text* own = self;
    int i = 0;
    for (; i < n && own->at < own->size; ++i) to[i] = own->text[own->at++];
    return i;
}
static long own_seek(void* self, long to, int from) {
    struct own_text* own = self;
    return own->at = (from == 0 ? 0 : from == 1 ? own->at : own->size) + to;
}
static int own_close(void* self) { return ((struct own_text*)self)->closed++; }

static int still(const unsigned char* from, int n) {
    while (n--) if (*from++ != 0xA5) return 0;
    return 1;
}
static void test_bionic_layouts(void) {
    unsigned char room[1400];
    memset(room, 0xA5, sizeof room);
    const int named = uname(room);
    check("uname is Linux on ARM and writes 390 bytes", named == 0 && !strcmp((char*)room, "Linux") && !strcmp((char*)room + 4 * 65, "armv7l") && still(room + 6 * 65, 800), "named", named);
    memset(room, 0xA5, sizeof room);
    check("getrlimit writes two words", getrlimit(7, room) == 0 && *(unsigned*)room == 1024 && still(room + 8, 64), "files", *(int*)room);
    const unsigned* user = getpwuid(getuid());
    memset(room, 0xA5, sizeof room);
    void* result = 0;
    const int copied = getpwuid_r(getuid(), room, 0, 0, &result);
    check("getpwuid has bionic's layout", user && (int)user[2] == getuid() && !strcmp((const char*)user[5], "/system/bin/sh") && copied == 0 && result == room && still(room + 24, 64), "copied", copied);
    check("priorities and numbers of calls are Linux's", sched_getscheduler(0) == 0 && sched_get_priority_max(1) == 99 && sched_get_priority_max(0) == 0 && syscall(224) == gettid(), "tid", (int)syscall(224));
    struct own_text own = {"first\nsecond", 0, 12, 0};
    void* file = funopen(&own, own_read, 0, own_seek, own_close);
    const int ok = file && fgets((char*)room, 64, file) && !strcmp((char*)room, "first\n") && fseek(file, -3, 2) == 0 && fgets((char*)room, 64, file) && !strcmp((char*)room, "ond");
    check("funopen seeks with 32-bit positions", ok && fclose(file) == 0 && own.closed == 1, "closed", own.closed);
}

extern void* __cxa_get_exception_ptr(void* of);
extern unsigned _Unwind_GetRegionStart(void* of);
extern int getppid(void);
static void test_own_cxx(void) {
    check("throwing and catching come from the C++ library a game brings", __cxa_get_exception_ptr((void*)8) == (void*)0x123C && _Unwind_GetRegionStart((void*)8) == 0x4329, "got", (int)(size_t)__cxa_get_exception_ptr((void*)8));
    check("what Android has comes from Android", getppid() != -7, "got", getppid());
}

extern const int* const own_near[70];
extern const struct __attribute__((packed)) Odd { char gap; const int* at; } own_odd[6];
extern void* const own_far[24];
static void test_packed_library(void) {
    check("pointers in a library with packed relocations", *own_near[0] == 11 && *own_near[1] == 22 && !own_near[2] && *own_near[3] == 33 && !own_near[67] &&
          *own_near[68] == 11 && *own_near[69] == 33, "first", *own_near[0]);
    int good = 1;
    for (int i = 0; i < 6; ++i) good &= *own_odd[i].at == 11 * (i % 3 + 1);
    check("and those at odd places", good, "first", *own_odd[0].at);
    check("and those to other libraries", ((int (*)(void))own_far[0])() == -7 && own_far[4] == own_far[19] && own_far[4] != own_far[23] && ((unsigned (*)(const char*))own_far[23])("four") == 4,
          "got", (int)(size_t)own_far[23]);
}

extern int mkdir(const char* path, unsigned mode);
extern void* opendir(const char* path);
extern void rewinddir(void* dir);
extern int renameat(int dir, const char* name, int to_dir, const char* to);
extern int symlinkat(const char* target, int dir, const char* name);
extern long readlinkat(int dir, const char* name, char* to, size_t size);
extern int dirfd(void* folder);
extern int fstatat(int dir, const char* name, void* to, int flags);
extern int unlinkat(int dir, const char* name, int flags);
extern int clock_nanosleep(int clock, int flags, const void* asked, void* left);
extern long long lseek64(int fd, long long to, int from);
extern int sched_getaffinity(int who, size_t size, void* cores);
extern long sysconf(int name);
extern int fpathconf(int fd, int name);
extern int symlink(const char* to, const char* at);
extern size_t strlen(const char* text);
extern void* __memchr_chk(const void* in, int byte, size_t n, size_t size);
extern long __readlink_chk(const char* path, char* to, size_t n, size_t size);
extern void __FD_CLR_chk(int fd, void* set, size_t size);
extern const char* hstrerror(int error);
struct Loaded { unsigned base; const char* name; const unsigned* headers; unsigned short count; };
extern int dl_iterate_phdr(int (*each)(struct Loaded*, size_t, void*), void* data);
static int library_here(struct Loaded* one, size_t size, void* found) {
    if (size < 16 || strcmp(one->name, "libhvmown.so")) return 0;
    for (int i = 0; i < one->count; ++i) {
        const unsigned* h = one->headers + i * 8;   /* type, offset, address, , , size */
        const unsigned at = one->base + h[2], what = (unsigned)(size_t)__cxa_get_exception_ptr & ~1u;
        if (h[0] == 1 && what >= at && what < at + h[5]) *(int*)found = 1;
    }
    return 7;
}
struct timer_event { int value, signal, notify; void (*function)(int); void* attributes; };   /* struct sigevent */
int timer_create(int, struct timer_event*, int*);
int timer_settime(int, int, const struct b3_itimerspec*, struct b3_itimerspec*);
int timer_gettime(int, struct b3_itimerspec*);
int timer_getoverrun(int);
int timer_delete(int);
int fchdir(int);
int chdir(const char*);
char* getcwd(char*, size_t);
int ftruncate64(int, long long);

static volatile int timer_calls, timer_value, timer_thread;
static void on_timer(int value) { timer_value = value; timer_thread = gettid(); timer_calls++; }

static void test_timers(void) {
    struct timer_event call = {77, 0, 2, on_timer, 0}, raise_it = {0, SIGUSR1, 0, 0, 0}, count = {0, 0, 1, 0, 0}, odd = {0, 0, 9, 0, 0};
    struct b3_itimerspec again = {{0, 10000000}, {0, 20000000}}, once = {{0, 0}, {0, 20000000}}, off = {{0, 0}, {0, 0}}, left = {{-1, -1}, {-1, -1}};
    int id = 0, other = 0;
    check("timer_create makes a timer", timer_create(1, &call, &id) == 0 && timer_settime(id, 0, &again, 0) == 0 && timer_gettime(id, &left) == 0 &&
          left.interval.tv_nsec == 10000000 && left.value.tv_sec == 0 && left.value.tv_nsec > 0, "errno", errno);
    for (int i = 0; i < 400 && timer_calls < 3; i++) usleep(5000);
    check("it calls the function again and again, on a thread of its own", timer_calls >= 3 && timer_value == 77 && timer_thread != gettid(), "calls", timer_calls);
    timer_settime(id, 0, &off, 0);
    usleep(30000);
    const int stopped = timer_calls;
    usleep(60000);
    check("and stops when told to", timer_calls == stopped && timer_gettime(id, &left) == 0 && left.value.tv_nsec == 0, "calls more", timer_calls - stopped);
    check("timer_delete takes it away", timer_delete(id) == 0 && timer_settime(id, 0, &again, 0) == -1 && errno == 22, "errno", errno);

    struct sigaction_t act = {0};
    act.handler = on_usr1;
    sigaction(SIGUSR1, &act, 0);
    usr1_hits = 0;
    const int made = timer_create(0, &raise_it, &id);
    timer_settime(id, 0, &once, 0);
    for (int i = 0; i < 400 && !usr1_hits; i++) usleep(5000);
    usleep(40000);
    check("a timer raises its signal, once", made == 0 && usr1_hits == 1, "times", usr1_hits);
    timer_delete(id);

    timer_create(1, &count, &id);
    timer_settime(id, 0, &once, 0);
    timer_gettime(id, &left);
    const long before = left.value.tv_nsec;
    usleep(40000);
    timer_gettime(id, &left);
    check("a silent timer only counts", before > 0 && left.value.tv_sec == 0 && left.value.tv_nsec == 0 && timer_getoverrun(id) == 0, "left", left.value.tv_nsec);
    timer_delete(id);
    check("timer_create refuses what it can't do", timer_create(1, &odd, &other) == -1 && errno == 22 && timer_create(99, &call, &other) == -1, "errno", errno);
}

/* Flutter reads the list to find any letters at all; older games open a font by its path. */
static void test_system_fonts(void) {
    const char* root = getenv("ANDROID_ROOT");
    check("ANDROID_ROOT says where Android is", root && !strcmp(root, "/system"), "set", root != 0);
    char text[800] = {0};
    unsigned char head[4] = {0};
    int lists = 0, fonts = 0;
    for (int i = 0; i < 3; ++i) {
        const char* const names[] = {"/system/etc/system_fonts.xml", "/system/etc/fallback_fonts.xml", "/system/etc/fonts.xml"};
        const int fd = openat(-100, names[i], 0, 0);
        memset(text, 0, sizeof text);
        lists += fd >= 0 && read(fd, text, sizeof text - 1) > 0 && strstr(text, "<familyset") && strstr(text, "Roboto-Regular.ttf");
        if (fd >= 0) close(fd);
    }
    for (int i = 0; i < 4; ++i) {
        const char* const names[] = {"/system/fonts/Roboto-Regular.ttf", "/system/fonts/Roboto-Bold.ttf", "/system/fonts/Roboto-Italic.ttf", "/system/fonts/DroidSans.ttf"};
        const int fd = openat(-100, names[i], 0, 0);
        fonts += fd >= 0 && read(fd, head, 4) == 4 && head[1] == 1 && lseek64(fd, 0, 2) > 50000;
        if (fd >= 0) close(fd);
    }
    check("Android's lists of fonts", lists == 3, "lists", lists);
    check("and the fonts themselves", fonts == 4, "fonts", fonts);
    check("a font that isn't there isn't there", access("/system/fonts/None.ttf", 0) == -1 && errno == 2, "errno", errno);
}

static void test_folder_calls(void) {
    struct { int s, ns; } at, rest = {0, 20000000};
    unsigned st[26];
    char text[16] = {0};
    mkdir("/tmp/hvm-dirfd", 0700);
    void* all = opendir("/tmp/hvm-dirfd");
    const int folder = all ? dirfd(all) : -1;
    const int file = openat(folder, "leaf", 2 | 0x40, 0600);
    check("dirfd gives a folder's descriptor", folder >= 0 && dirfd(all) == folder && file >= 0, "errno", errno);
    check("lseek64 goes where 32 bits can't", lseek64(file, 5000000000ll, 0) == 5000000000ll && lseek64(file, -1, 1) == 4999999999ll && lseek64(file, 0, 0) == 0, "errno", errno);
    symlink("leaf", "/tmp/hvm-dirfd/link");
    check("fstatat tells a link from its file", fstatat(folder, "link", st, 0x100) == 0 && (st[4] & 0xF000) == 0xA000 && fstatat(folder, "link", st, 0) == 0 && (st[4] & 0xF000) == 0x8000 &&
          fstatat(folder, "none", st, 0) == -1 && errno == 2, "mode", (int)st[4]);
    check("__readlink_chk reads it", __readlink_chk("/tmp/hvm-dirfd/link", text, 15, 16) == 4 && !strcmp(text, "leaf"), "errno", errno);
    check("ftruncate64 makes a file longer", ftruncate64(file, 300) == 0 && lseek64(file, 0, 2) == 300, "errno", errno);
    const int again = symlinkat("leaf", folder, "other") | renameat(folder, "other", folder, "third");
    memset(text, 0, sizeof text);
    const long length = readlinkat(folder, "third", text, sizeof text);
    check("symlinkat, renameat and readlinkat", again == 0 && length == 4 && !strcmp(text, "leaf") && readlinkat(folder, "other", text, sizeof text) == -1 && errno == 2 && renameat(folder, "none", -100, "/tmp/x") == -1, "errno", errno);
    unlinkat(folder, "third", 0);
    int once = 0, more = 0;
    void* twice = opendir("/tmp/hvm-dirfd");
    while (readdir(twice)) ++once;
    rewinddir(twice);
    while (readdir(twice)) ++more;
    closedir(twice);
    check("rewinddir starts a folder again", once == 4 && more == 4, "more", more);
    char home[256], here[256];
    getcwd(home, sizeof home);
    const int moved = fchdir(folder), there = access("leaf", 0);
    chdir(home);
    check("fchdir goes to an open folder", moved == 0 && there == 0 && getcwd(here, sizeof here) && !strcmp(home, here) && fchdir(999) == -1 && errno == 9, "errno", errno);
    check("unlinkat removes files and folders", unlinkat(folder, "link", 0) == 0 && unlinkat(folder, "leaf", 0) == 0 && unlinkat(-100, "/tmp/hvm-dirfd", 0x200) == 0 && fstatat(-100, "/tmp/hvm-dirfd", st, 0) == -1, "errno", errno);
    if (file >= 0) close(file);
    if (all) closedir(all);
    const int after_close = fstatat(folder, "leaf", st, 0), still = lseek64(folder, 0, 1) != -1;
    check("closedir closes that descriptor too", after_close == -1 && !still, "which", after_close * 10 + still);

    struct { int s, ns; } before, after;
    clock_gettime(1, &before);
    at.s = before.s + (before.ns + 40000000) / 1000000000;
    at.ns = (before.ns + 40000000) % 1000000000;
    const int slept = clock_nanosleep(1, 1, &at, 0);   /* until then */
    clock_gettime(1, &after);
    const int first = (after.s - before.s) * 1000 + (after.ns - before.ns) / 1000000;
    clock_nanosleep(1, 0, &rest, 0);                     /* for so long */
    clock_gettime(1, &before);
    const int second = (before.s - after.s) * 1000 + (before.ns - after.ns) / 1000000;
    check("clock_nanosleep sleeps until a moment, or for a while", slept == 0 && first >= 39 && first < 2000 && second >= 19 && second < 2000 && clock_nanosleep(99, 0, &rest, 0) == 22, "ms", first);

    unsigned cores[4] = {~0u, ~0u, ~0u, ~0u}, set[32];
    int count = 0;
    const int known = sched_getaffinity(0, sizeof cores, cores);
    for (int i = 0; i < 128; ++i) count += cores[i / 32] >> (i % 32) & 1;
    check("sched_getaffinity names as many cores as sysconf", known >= 0 && count == sysconf(0x61), "cores", count);
    memset(set, 0xFF, sizeof set);
    __FD_CLR_chk(35, set, sizeof set);
    check("__FD_CLR_chk takes one out", set[0] == ~0u && set[1] == ~8u, "set", (int)set[1]);
    check("__memchr_chk, hstrerror and fpathconf", (const char*)__memchr_chk("four", 'u', 4, 5) - "four" == 2 && !strcmp(hstrerror(1), "Unknown host") && fpathconf(1, 4) == 4096, "max", fpathconf(1, 4));
    int found = 0;
    check("dl_iterate_phdr names the library that holds a function", dl_iterate_phdr(library_here, &found) == 7 && found, "found", found);
}

static void test_phase_b3(void) {
    test_packed_library();
    test_own_cxx();
    test_bionic_layouts();
    test_folder_descriptors();
    test_folder_calls();
    test_timers();
    test_b3_sockets();
    test_b3_descriptors();
    test_b3_files();
}
