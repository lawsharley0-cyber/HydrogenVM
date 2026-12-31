/* Legacy FWGS uses one integer for the requested stencil depth and queries
   the chosen EGL config through the activity. Exercise the real JNI path. */
#include "../hvm_android.h"
#define SAY(text) write(1, text, sizeof(text) - 1)
extern char* getenv(const char*);
extern void glTexEnvi(unsigned, unsigned, int);
extern void glGetIntegerv(unsigned, int*);
extern unsigned glGetError(void);
extern void glViewport(int, int, int, int);
extern void glEnable(unsigned);
extern void glEnableClientState(unsigned);
extern void glActiveTexture(unsigned);
extern void glClientActiveTexture(unsigned);
extern void glBindTexture(unsigned, unsigned);
extern void glTexParameteri(unsigned, unsigned, int);
extern void glTexImage2D(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
extern void glVertexPointer(int, unsigned, int, const void*);
extern void glTexCoordPointer(int, unsigned, int, const void*);
extern void glDrawArrays(unsigned, int, int);
extern void glReadPixels(int, int, int, int, unsigned, unsigned, void*);

// Draw a four-colour surface modulated by a separate light map. Missing
// base colour, disabled texture coordinates or a missing second unit all
// produce a different pair of pixels.
static int texturedSurface(void) {
    const float vertices[] = {-1,-1, 1,-1, -1,1, 1,1};
    const float uv[] = {0,0, 1,0, 0,1, 1,1};
    const unsigned char base[] = {240,40,20,255, 20,220,60,255, 40,10,160,255, 10,10,10,255};
    const unsigned char light[] = {128,128,128,255};
    glViewport(0,0,16,16);
    glVertexPointer(2, 0x1406, 0, vertices);
    glEnableClientState(0x8074);
    for (unsigned unit = 0; unit < 2; ++unit) {
        glActiveTexture(0x84c0 + unit);
        glClientActiveTexture(0x84c0 + unit);
        glEnable(0x0de1);
        glBindTexture(0x0de1, 1 + unit);
        glTexParameteri(0x0de1, 0x8191, 1); // GENERATE_MIPMAP
        glTexParameteri(0x0de1, 0x2801, 0x2700);
        glTexParameteri(0x0de1, 0x2800, 0x2600);
        const int size = unit ? 1 : 2;
        glTexImage2D(0x0de1, 0, 0x1908, size, size, 0, 0x1908, 0x1401, unit ? light : base);
        glTexCoordPointer(2, 0x1406, 0, uv);
        glEnableClientState(0x8078);
    }
    glDrawArrays(5, 0, 4);
    unsigned char left[4] = {0}, right[4] = {0};
    glReadPixels(3,3,1,1,0x1908,0x1401,left);
    glReadPixels(12,3,1,1,0x1908,0x1401,right);
    // FWGS R_SetLightmap with overbright enabled.
    glTexEnvi(0x2300, 0x2200, 0x8570); // COMBINE
    glTexEnvi(0x2300, 0x8571, 0x2100); // MODULATE
    glTexEnvi(0x2300, 0x8580, 0x8578); // PREVIOUS
    glTexEnvi(0x2300, 0x8581, 0x1702); // TEXTURE
    glTexEnvi(0x2300, 0x8573, 2);      // RGB_SCALE
    glDrawArrays(5, 0, 4);
    unsigned char bright[4] = {0};
    glReadPixels(3,3,1,1,0x1908,0x1401,bright);
    if (bright[0] < 234 || bright[0] > 246 || bright[1] > 45) { SAY("FAIL overbright light map\n"); return 0; }
    // A probe beyond the ES1 limit must not move the underlying ES2 binding.
    int units = 0, active = 0;
    glGetIntegerv(0x84e2, &units);
    glGetError();
    glActiveTexture(0x84c0 + units);
    glGetIntegerv(0x84e0, &active);
    if (active != 0x84c1 || glGetError() != 0x500) { SAY("FAIL texture unit probe\n"); return 0; }
    return left[0] >= 116 && left[0] <= 124 && left[1] < 25 &&
           right[1] >= 106 && right[1] <= 114 && right[0] < 15;
}

int Java_in_celest_xash3d_XashActivity_nativeInit(JNIEnv* env, void* cls, void* args) {
    (void)args;
    void* (*method)(JNIEnv*, void*, const char*, const char*) = (void*)(*env)[113];
    unsigned char (*boolean)(JNIEnv*, void*, void*, ...) = (void*)(*env)[117];
    int (*integer)(JNIEnv*, void*, void*, ...) = (void*)(*env)[129];
    void* create = method(env, cls, "createGLContext", "(I)Z");
    void* attr = method(env, cls, "getGLAttribute", "(I)I");
    if (boolean(env, cls, create, 8) && integer(env, cls, attr, 0x3025) >= 16 && integer(env, cls, attr, 0x3024) > 0)
        SAY("ok XashActivity creates a window and reads its depth and red bits\n");
    else SAY("FAIL XashActivity creates a window and reads its depth and red bits\n");
    if (getenv("XASH3D_BASEDIR") && getenv("XASH3D_GAMELIBDIR") && getenv("XASH3D_ENGLIBDIR"))
        SAY("ok XashActivity receives the data and library directories\n");
    else SAY("FAIL XashActivity receives the data and library directories\n");
    if (texturedSurface()) SAY("ok XashActivity combines base texture and light map\n");
    else SAY("FAIL XashActivity combines base texture and light map\n");
    SAY("done: XashActivity driver\n");
    return 0;
}
