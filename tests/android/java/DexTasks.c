// What a game leaves for later runs later, in its order: a pool's task before Future.get returns, then, once onCreate is
// over, what was posted at once, and the delayed ones by their time and not by the order they were posted in.
#include "../hvm_android.h"

__attribute__((visibility("default")))
void Java_test_Tasks_check(void* env, void* cls, int stage) {
    (void)env;
    (void)cls;
    static int expected = 1, mismatch = 0;
    if (stage != expected++) mismatch = 1;
    if (expected == 6) {
        static const char passed[] = "ok pool tasks, posted and delayed runnables run later and in order\ndone: DEX tasks\n";
        static const char failed[] = "FAIL pool tasks, posted and delayed runnables run later and in order\ndone: DEX tasks\n";
        if (mismatch) write(1, failed, sizeof(failed) - 1);
        else write(1, passed, sizeof(passed) - 1);
    }
}
