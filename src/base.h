// Fixed-size types and assertions, used by every file.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t  u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t  i32;
typedef float    f32;
typedef double   f64;

// Assertions are for our own bugs: they print the failed condition and crash.
// Things that can normally happen (an old handle, a full arena) return a value.
// Never put real work inside one: ASSERT_SLOW disappears from release builds.
_Noreturn void assert_fail(const char *expr, const char *file, int line);

#define ASSERT(x) ((x) ? (void)0 : assert_fail(#x, __FILE__, __LINE__))

#ifdef SLOW_CHECKS
#define ASSERT_SLOW(x) ASSERT(x)
#else
#define ASSERT_SLOW(x) ((void)0)
#endif
