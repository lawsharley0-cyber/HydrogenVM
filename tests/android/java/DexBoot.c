// The checks are in Boot.java; this prints them.
#include "../hvm_android.h"

#ifndef CHECK
#define CHECK Java_test_Boot_check
#define WHAT "FAIL Android's own java.util.concurrent, check 00\n"
#define DONE "done: Android's own classes\n"
#endif

__attribute__((visibility("default")))
void CHECK(void* env, void* cls, int number, int good) {
    (void)env;
    (void)cls;
    char line[] = WHAT;
    if (number == 0) {
        static const char end[] = DONE;
        static const char bad[] = "FAIL not every check ran\n";
        if (!good) write(1, bad, sizeof(bad) - 1);
        write(1, end, sizeof(end) - 1);
        return;
    }
    line[sizeof(line) - 4] = (char)('0' + number / 10);
    line[sizeof(line) - 3] = (char)('0' + number % 10);
    if (good) {
        line[2] = 'o';
        line[3] = 'k';
        write(1, line + 2, sizeof(line) - 3);
    } else {
        write(1, line, sizeof(line) - 1);
    }
}
