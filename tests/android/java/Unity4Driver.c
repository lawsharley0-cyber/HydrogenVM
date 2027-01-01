/* A Unity 4 player as the Unity driver meets it: libunity.so registers UnityPlayer's natives in
   JNI_OnLoad, with Unity 4's one-argument nativeRecreateGfxState(Surface). Unity 5 added a
   leading int; a driver that always passes (0, surface) hands Unity 4 a null Surface, and its
   render loop then waits forever for a window (Crossy Road 0.1.9 on the phone, #530). */
#include "../hvm_android.h"

#define EXPORT __attribute__((visibility("default")))

typedef void* Object;
typedef const void* const* JavaVM;
typedef struct { const char* name; const char* signature; void* function; } NativeMethod;

void* ANativeWindow_fromSurface(JNIEnv* env, Object surface);

static int recreated, gotWindow, reported;

static void say(const char* s) {
    size_t n = 0;
    while (s[n]) ++n;
    write(1, s, n);
}

static void recreateGfxState(JNIEnv* env, Object self, Object surface) {
    (void)self;
    ++recreated;
    gotWindow = surface && ANativeWindow_fromSurface(env, surface) != 0;
}

static unsigned char render(JNIEnv* env, Object self) {
    (void)env;
    (void)self;
    if (!reported) {
        reported = 1;
        say(recreated && gotWindow ? "ok " : "FAIL ");
        say("Unity 4 nativeRecreateGfxState(Surface) receives a window before the first nativeRender\n");
        say("done: Unity 4 driver\n");
    }
    return 1;
}

// Unity versions using JNIBridge's Class[] overload deliver startup work via Runnable.
static int ran;
EXPORT Object Java_bitter_jnibridge_JNIBridge_invoke(JNIEnv* env, Object cls, unsigned long long id,
                                                     Object method, Object args) {
    (void)env; (void)cls; (void)args;
    if (method && id == 0x1122334455667788ULL) ++ran;
    return 0;
}

static void testRunnable(JNIEnv* env) {
    Object (*find)(JNIEnv*, const char*) = (void*)(*env)[6];
    Object (*array)(JNIEnv*, int, Object, Object) = (void*)(*env)[172];
    Object (*lookup)(JNIEnv*, Object, const char*, const char*) = (void*)(*env)[113];
    Object (*make)(JNIEnv*, Object, Object, const void*) = (void*)(*env)[116];
    Object (*instance)(JNIEnv*, Object, const char*, const char*) = (void*)(*env)[33];
    void (*call)(JNIEnv*, Object, Object, const void*) = (void*)(*env)[63];
    Object bridge = find(env, "bitter/jnibridge/JNIBridge"), runnable = find(env, "java/lang/Runnable");
    Object interfaces = array(env, 1, find(env, "java/lang/Class"), runnable);
    Object factory = lookup(env, bridge, "newInterfaceProxy", "(J[Ljava/lang/Class;)Ljava/lang/Object;");
    unsigned long long args[] = {0x1122334455667788ULL, (unsigned)interfaces};
    Object proxy = make(env, bridge, factory, args);
    if (proxy) call(env, proxy, instance(env, runnable, "run", "()V"), 0);
    say(ran == 1 ? "ok " : "FAIL ");
    say("Unity Class array proxy forwards Runnable with the full callback handle\n");
}

EXPORT int JNI_OnLoad(JavaVM* vm, void* reserved) {
    (void)reserved;
    JNIEnv* env = 0;
    int (*getEnv)(JavaVM*, JNIEnv**, int) = (void*)(*vm)[6];
    if (getEnv(vm, &env, 0x10006) != 0 || !env) return -1;
    testRunnable(env);
    Object (*findClass)(JNIEnv*, const char*) = (void*)(*env)[6];
    int (*registerNatives)(JNIEnv*, Object, const NativeMethod*, int) = (void*)(*env)[215];
    const NativeMethod natives[] = {
        {"nativeRecreateGfxState", "(Landroid/view/Surface;)V", (void*)recreateGfxState},
        {"nativeRender", "()Z", (void*)render},
    };
    Object player = findClass(env, "com/unity3d/player/UnityPlayer");
    if (!player || registerNatives(env, player, natives, 2) != 0) {
        say("FAIL Unity 4 player registers its natives\ndone: Unity 4 driver\n");
        return -1;
    }
    return 0x10006;
}
