// The library that libhvmtestlab.so needs, as a game needs libc++_shared.so. test_own_cxx in testlab.c asks who answers.
void* __cxa_get_exception_ptr(void* of) { return (char*)of + 0x1234; }   // Android has none: this one counts
unsigned _Unwind_GetRegionStart(void* of) { return (unsigned)of + 0x4321; }
void* memcpy(void*, const void*, unsigned);
unsigned strlen(const char*);
int getppid(void) { return -7; }                                          // Android's own comes first

// As libraries for Android 9 and newer are linked (android_testlab.py): no DT_HASH, and packed relocations. Pointers in
// itself 4, 8 and 260 bytes apart (DT_RELR), at odd places, and to what others have (DT_ANDROID_REL).
static const int kNumbers[3] = {11, 22, 33};
const int* const own_near[70] = {[0] = kNumbers, [1] = kNumbers + 1, [3] = kNumbers + 2, [68] = kNumbers, [69] = kNumbers + 2};
struct __attribute__((packed)) Odd { char gap; const int* at; };
const struct Odd own_odd[6] = {{1, kNumbers}, {1, kNumbers + 1}, {1, kNumbers + 2}, {1, kNumbers}, {1, kNumbers + 1}, {1, kNumbers + 2}};
#define FOUR(x) x, x, x, x
void* const own_far[24] = {FOUR(getppid), FOUR(memcpy), FOUR(getppid), FOUR(memcpy), FOUR(memcpy), FOUR(strlen)};
