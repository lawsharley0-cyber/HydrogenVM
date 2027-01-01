// The checks are in Screens.java; this prints them.
#define CHECK Java_hvm_screens_Screens_check
#define WHAT "FAIL a game's own screens, check 00\n"
#define DONE "done: a game's own screens\n"
#include "DexBoot.c"

// A game that asks for OpenGL ES 3 brings code that loads its library.
void* dlopen(const char* name, int flags);
int JNI_OnLoad(void* vm, void* reserved) {
    dlopen("libGLESv3.so", 0);
    return 0x00010006;
}
