/* Legacy FWGS uses one integer for the requested stencil depth and queries
   the chosen EGL config through the activity. Exercise the real JNI path. */
#include "../hvm_android.h"
#define SAY(text) write(1, text, sizeof(text) - 1)
extern char* getenv(const char*);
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
    SAY("done: XashActivity driver\n");
    return 0;
}
