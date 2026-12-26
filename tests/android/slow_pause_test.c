/* HydrogenVM Android Test Lab — a game in very slow motion is put away, and hears of it at once.
 *
 * tools/android_testlab.py runs it at a tenth of its speed, where a frame lasts 167 ms of the phone's time and 17 ms of the
 * game's. It leaves the game three times, each time soon after a frame. A game that hears of it only when that frame is over
 * has less time to save, or none at all.
 */
#include "hvm_android.h"

#define EXPORT __attribute__((visibility("default")))

typedef void* Object;
typedef const void* const* JavaVM;
typedef struct { const char* name; const char* signature; void* function; } NativeMethod;

static long long frameNs, waitedNs[3];
static int pauses;

static void say(const char* s) {
    size_t n = 0;
    while (s[n]) ++n;
    write(1, s, n);
}
static long long nowNs(void) {
    timespec_t t;
    clock_gettime(1, &t);   /* CLOCK_MONOTONIC */
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static unsigned char render(JNIEnv* env, Object self) {
    (void)env; (void)self;
    frameNs = nowNs();
    return 1;
}
static unsigned char paused(JNIEnv* env, Object self) {
    (void)env; (void)self;
    if (pauses < 3) waitedNs[pauses] = nowNs() - frameNs;
    if (++pauses != 3) return 1;
    long long shortest = waitedNs[0];
    for (int i = 1; i < 3; ++i) if (waitedNs[i] < shortest) shortest = waitedNs[i];
    say(frameNs && shortest < 13000000 ? "ok " : "FAIL ");   /* else each of the three waited for a whole frame */
    say("a game in slow motion that is put away hears of it before its frame is over\n");
    say("done: slow motion\n");
    return 1;
}

EXPORT int JNI_OnLoad(JavaVM* vm, void* reserved) {
    (void)reserved;
    JNIEnv* env = 0;
    int (*getEnv)(JavaVM*, JNIEnv**, int) = (void*)(*vm)[6];
    if (getEnv(vm, &env, 0x10006) != 0 || !env) return -1;
    Object (*findClass)(JNIEnv*, const char*) = (void*)(*env)[6];
    int (*registerNatives)(JNIEnv*, Object, const NativeMethod*, int) = (void*)(*env)[215];
    const NativeMethod natives[] = {{"nativeRender", "()Z", (void*)render}, {"nativePause", "()Z", (void*)paused}};
    Object player = findClass(env, "com/unity3d/player/UnityPlayer");
    if (!player || registerNatives(env, player, natives, 2) != 0) {
        say("FAIL the slow motion test registers its natives\ndone: slow motion\n");
        return -1;
    }
    return 0x10006;
}
