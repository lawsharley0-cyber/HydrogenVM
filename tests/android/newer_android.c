/* A game for newer Android (tools/android_testlab.py gives it its manifests): for Android 8 and up, where it needs OpenGL
 * ES 3, and for 4.1 and up, where it can do without. What it is told must fit together, natively as in Java: sound
 * libraries choose by it. */
#include "hvm_android.h"

extern int __system_property_get(const char* name, char* value);
extern void* dlopen(const char* name, int how);
extern void* eglGetDisplay(void* native);
extern unsigned eglInitialize(void* display, int* major, int* minor);
extern unsigned eglChooseConfig(void* display, const int* wanted, void** configs, int room, int* found);
extern void* eglCreateContext(void* display, void* config, void* shared, const int* wanted);
extern int eglGetError(void);
extern unsigned eglCopyBuffers(void* display, void* surface, void* pixmap);

static int failures;
static size_t len(const char* s) { size_t n = 0; while (s[n]) n++; return n; }
static void say(const char* s) { write(1, s, len(s)); }
static int same(const char* a, const char* b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static void check(const char* name, int pass) {
    say(pass ? "ok " : "FAIL "); say(name); say(pass ? "\n" : ": wrong\n");
    failures += !pass;
}

int hvm_test_main(JNIEnv* env, void* vm) {
    char sdk[92] = {0}, release[92] = {0};
    (void)env; (void)vm;
    __system_property_get("ro.build.version.sdk", sdk);
    __system_property_get("ro.build.version.release", release);
    const int newer = same(sdk, "26");
    check("the properties name the version the game is for", newer ? same(release, "8.0.0") : same(sdk, "19") && same(release, "4.4.4"));
    void* audio = dlopen("libaaudio.so", 2);
    check("AAudio is there from Android 8 on", newer ? audio && dlsym(audio, "AAudio_createStreamBuilder") : !audio);
    void* display = eglGetDisplay(0);
    void* config = 0;
    int found = 0;
    const int wanted[] = {0x3038}, version[] = {0x3098, 3, 0x3038};
    eglInitialize(display, 0, 0);
    eglChooseConfig(display, wanted, &config, 1, &found);
    eglGetError();
    void* es3 = eglCreateContext(display, config, 0, version);
    const int error = eglGetError();
    check("OpenGL ES 3 is given to the game that can't do without", newer ? es3 && error == 0x3000 : !es3 && error == 0x3009);
    check("eglCopyBuffers says that there are no pixmaps", dlsym(RTLD_DEFAULT, "eglCopyBuffers") && !eglCopyBuffers(display, 0, 0) && eglGetError() == 0x300A);
    say("done: "); say(failures ? "some" : "0"); say(" failure(s)\n");
    return failures;
}
