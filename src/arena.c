#include "arena.h"
#include <sanitizer/asan_interface.h>
#include <string.h>

void arena_init(Arena *a, void *mem, size_t cap) {
    ASSERT(mem != NULL);
    ASSERT((uintptr_t)mem % 16 == 0);
    ASSERT(cap > 0);
    *a = (Arena){.base = mem, .cap = cap};
    ASAN_POISON_MEMORY_REGION(a->base, a->cap);
}

void arena_reset(Arena *a) {
    ASSERT(a->base != NULL);
    ASSERT(a->used <= a->cap);
    ASAN_POISON_MEMORY_REGION(a->base, a->cap);
    a->used = 0;
}

void *arena_alloc(Arena *a, size_t size, size_t align) {
    ASSERT(a->base != NULL);
    ASSERT(a->used <= a->cap);
    ASSERT(size > 0);
    ASSERT(align > 0);
    ASSERT((align & (align - 1)) == 0);
    ASSERT(align <= ARENA_MAX_ALIGN);
    if (align < 8) align = 8; // ASan tracks memory in groups of 8 bytes

    uintptr_t next = (uintptr_t)a->base + a->used;
    size_t    start = a->used + (size_t)(-next & (align - 1));
    if (start > a->cap) return NULL;
    if (size > a->cap - start) return NULL;

    size_t end = start + size;
    a->used = a->cap - end < ARENA_GAP ? a->cap : end + ARENA_GAP;
    if (a->used > a->peak) a->peak = a->used;

    u8 *p = a->base + start;
    ASSERT((uintptr_t)p % align == 0);
    ASAN_UNPOISON_MEMORY_REGION(p, size);
    memset(p, 0, size);
    return p;
}

void *arena_alloc_array(Arena *a, size_t count, size_t size, size_t align) {
    ASSERT(count > 0);
    ASSERT(size > 0);
    if (count > SIZE_MAX / size) return NULL;
    return arena_alloc(a, count * size, align);
}

static void *arena_alloc_fn(void *ctx, size_t size, size_t align) {
    return arena_alloc(ctx, size, align);
}

static void arena_free_fn(void *ctx, void *ptr, size_t size) {
    Arena *a = ctx;
    ASSERT((u8 *)ptr >= a->base);
    ASSERT((u8 *)ptr + size <= a->base + a->cap);
    ASAN_POISON_MEMORY_REGION(ptr, size);
}

Allocator arena_allocator(Arena *a) {
    ASSERT(a->base != NULL);
    return (Allocator){.alloc = arena_alloc_fn, .free = arena_free_fn, .ctx = a};
}
