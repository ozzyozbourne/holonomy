#include "base.h"
#include <stdio.h>

_Noreturn void assert_fail(const char *expr, const char *file, int line) {
    fprintf(stderr, "%s:%d: assertion failed: %s\n", file, line, expr);
    __builtin_trap();
}
