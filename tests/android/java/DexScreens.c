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

// Pixels.java: pictures that native code draws (android/bitmap.h, android/native_window.h).
typedef struct { unsigned width, height, stride; int format; unsigned flags; } BitmapInfo;
typedef struct { int width, height, stride, format; void* bits; unsigned reserved[6]; } WindowBuffer;
int AndroidBitmap_getInfo(void* env, void* bitmap, BitmapInfo* info);
int AndroidBitmap_lockPixels(void* env, void* bitmap, void** pixels);
int AndroidBitmap_unlockPixels(void* env, void* bitmap);
void* ANativeWindow_fromSurface(void* env, void* surface);
void ANativeWindow_release(void* window);
int ANativeWindow_setBuffersGeometry(void* window, int width, int height, int format);
int ANativeWindow_lock(void* window, WindowBuffer* buffer, int* bounds);
int ANativeWindow_unlockAndPost(void* window);

// Each pixel gets its place as its colour; what was there is added up into the answer.
__attribute__((visibility("default"))) int Java_hvm_screens_Pixels_paint(void* env, void* cls, void* bitmap) {
    BitmapInfo info;
    void* pixels = 0;
    (void)cls;
    if (AndroidBitmap_getInfo(env, bitmap, &info) || AndroidBitmap_lockPixels(env, bitmap, &pixels) || !pixels) return -1;
    unsigned was = 0;
    for (unsigned y = 0; y < info.height; ++y) {
        unsigned char* row = (unsigned char*)pixels + y * info.stride;
        for (unsigned x = 0; x < info.width; ++x) {
            if (info.format == 1) {
                was += row[x * 4];
                row[x * 4] = (unsigned char)(x * 10), row[x * 4 + 1] = (unsigned char)(y * 10), row[x * 4 + 2] = 0, row[x * 4 + 3] = 255;
            } else if (info.format == 4) {
                was += ((unsigned short*)row)[x];
                ((unsigned short*)row)[x] = x < y ? 0xF800 : 0x001F;
            }
        }
    }
    if (AndroidBitmap_unlockPixels(env, bitmap)) return -2;
    return (int)(was + info.width * 100000 + info.format * 10000000);
}
static void columns(const WindowBuffer* b, int from, int to, unsigned short color) {
    for (int y = 0; y < b->height; ++y)
        for (int x = from; x < to; ++x) ((unsigned short*)b->bits)[y * b->stride + x] = color;
}
// 0, or the number of the step that went wrong.
__attribute__((visibility("default"))) int Java_hvm_screens_Pixels_show(void* env, void* cls, void* surface) {
    WindowBuffer b = {0, 0, 0, 0, 0, {0}};
    int bounds[4] = {0, 0, 10, 20};
    (void)cls;
    void* window = ANativeWindow_fromSurface(env, surface);
    if (!window || ANativeWindow_setBuffersGeometry(window, 40, 20, 4)) return 1;
    if (ANativeWindow_unlockAndPost(window) == 0) return 2;
    if (ANativeWindow_lock(window, &b, bounds)) return 3;
    if (b.width != 40 || b.height != 20 || b.stride < 40 || b.format != 4 || !b.bits) return 4;
    if (bounds[0] || bounds[1] || bounds[2] != 40 || bounds[3] != 20) return 5;   // a new picture: all of it
    if (ANativeWindow_lock(window, &b, 0) == 0) return 6;
    columns(&b, 0, 20, 0xF800);
    columns(&b, 20, 40, 0x07E0);
    if (ANativeWindow_unlockAndPost(window)) return 7;
    bounds[2] = 10;
    if (ANativeWindow_lock(window, &b, bounds)) return 8;
    if (bounds[2] != 10 || ((unsigned short*)b.bits)[15] != 0xF800) return 9;   // the rest is as it was
    columns(&b, 0, 10, 0x001F);
    if (ANativeWindow_unlockAndPost(window)) return 10;
    ANativeWindow_release(window);
    return 0;
}
