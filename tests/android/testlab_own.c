// The library that libhvmtestlab.so needs, as a game needs libc++_shared.so. test_own_cxx in testlab.c asks who answers.
void* __cxa_get_exception_ptr(void* of) { return (char*)of + 0x1234; }   // Android has none: this one counts
unsigned _Unwind_GetRegionStart(void* of) { return (unsigned)of + 0x4321; }
int getppid(void) { return -7; }                                          // Android's own comes first
