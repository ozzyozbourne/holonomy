// Arena: hands out pieces of one block of memory, front to back, and frees them
// all at once with arena_reset. The permanent arena is simply never reset; the
// frame arena is reset every frame.
#pragma once
#include "base.h"

// How containers ask for memory. alloc returns NULL when there is none left.
typedef struct {
    void *(*alloc)(void *ctx, size_t size, size_t align);
    void (*free)(void *ctx, void *ptr, size_t size);
    void *ctx;
} Allocator;

// Unused bytes after every piece, so ASan catches running off the end of one.
// Present in every build, so memory is laid out the same way in all of them.
#define ARENA_GAP       16
#define ARENA_MAX_ALIGN 16384

typedef struct {
    u8    *base;
    size_t cap;
    size_t used;
    size_t peak; // most ever used, for choosing a good size
} Arena;

void arena_init(Arena *a, void *mem, size_t cap); // mem must be 16-byte aligned
void arena_reset(Arena *a);

// Zeroed memory, at least 8-byte aligned. NULL if it doesn't fit.
void *arena_alloc(Arena *a, size_t size, size_t align);

#define ARENA_NEW(a, T, count) ((T *)arena_alloc_array((a), (count), sizeof(T), _Alignof(T)))
void *arena_alloc_array(Arena *a, size_t count, size_t size, size_t align);

Allocator arena_allocator(Arena *a); // its free does nothing until the next reset
