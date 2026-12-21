/* HydrogenVM Android Test Lab — a native game is paused, resumed and closed.
 *
 * Exports ANativeActivity_onCreate, so HydrogenVM runs it through a native engine driver (no Java
 * bytecode). tools/android_testlab.py leaves the game at 0.6 s, returns at 1.2 s and closes it at
 * 2 s. Expected order, from the Android activity lifecycle:
 *   start  resume  |  pause (left)  resume (returned)  |  pause (closed: the last chance to save)
 */
#include "hvm_android.h"

typedef struct Callbacks {
    void (*onStart)(void*);
    void (*onResume)(void*);
    void* (*onSaveInstanceState)(void*, size_t*);
    void (*onPause)(void*);
} Callbacks;
typedef struct Activity { Callbacks* callbacks; } Activity;

static size_t s_len(const char* s) { size_t n = 0; while (s[n]) n++; return n; }
static void say(const char* s) { write(1, s, s_len(s)); }
static void check(const char* name, int pass, const char* why) {
    say(pass ? "ok " : "FAIL "); say(name);
    if (!pass) { say(": "); say(why); }
    say("\n");
}

static int g_resumes, g_pauses;

static void on_resume(void* a) {
    (void)a;
    if (++g_resumes == 2) check("a native game resumes when the player returns", g_pauses == 1, "resumed without having been paused");
}
static void on_pause(void* a) {
    (void)a;
    ++g_pauses;
    if (g_pauses == 1) check("a native game is paused when the player leaves", g_resumes == 1, "paused before it was resumed");
    if (g_pauses == 2) {
        check("a native game can save when the player closes it", g_resumes == 2, "closed without having resumed");
        say("done: native lifecycle\n");
    }
}

__attribute__((visibility("default")))
void ANativeActivity_onCreate(Activity* activity, void* savedState, size_t savedStateSize) {
    (void)savedState; (void)savedStateSize;
    activity->callbacks->onResume = on_resume;
    activity->callbacks->onPause = on_pause;
}
