#include "arena.h"
#include "pt.h"
#include "slotmap.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HAS_ASAN 1
#endif
#endif

// ---------------------------------------------------------------- test allocator
// malloc that can be told to fail, and checks that frees match allocations.

typedef struct {
    struct { void *ptr; size_t size; } blocks[40];
    u32  count, denied;
    bool deny;
} TestMem;

static void *test_alloc(void *ctx, size_t size, size_t align) {
    TestMem *tm = ctx;
    if (tm->deny) { tm->denied++; return NULL; }
    ASSERT(tm->count < 40);
    void *p = NULL;
    ASSERT(posix_memalign(&p, align, size) == 0);
    memset(p, 0xA5, size); // the map must not count on zeroed memory
    tm->blocks[tm->count].ptr = p;
    tm->blocks[tm->count++].size = size;
    return p;
}

static void test_free(void *ctx, void *ptr, size_t size) {
    TestMem *tm = ctx;
    for (u32 i = 0; i < tm->count; i++) {
        if (tm->blocks[i].ptr != ptr) continue;
        ASSERT(tm->blocks[i].size == size);
        tm->blocks[i] = tm->blocks[--tm->count];
        memset(ptr, 0x5A, size); // also proves the block was unpoisoned
        free(ptr);
        return;
    }
    ASSERT(false); // freed something never allocated
}

// ---------------------------------------------------------------- slot map vs model
// The model is a plain list of every handle ever issued. After every step the map
// must agree with it about all of them, and must refuse every wrong operation.

enum { LIVE, KILLED, GONE };
#define ISSUED_MAX 256
#define ITEM_MAX   1040

typedef struct {
    Handle    h;
    u32       state;
    u8        value; // the item is this byte, repeated with a twist
    const u8 *ptr;
} Issued;

typedef struct {
    SlotMap map;
    TestMem tm;
    u32     item_size;
    Issued  all[ISSUED_MAX];
    u32     count, live, free, len;
} World;

static u8 item_byte(u8 value, u32 i) { return (u8)(value + i * 7); }

static bool was_issued(const World *w, Handle h) {
    for (u32 i = 0; i < w->count; i++)
        if (w->all[i].h.idx == h.idx && w->all[i].h.gen == h.gen) return true;
    return false;
}

static void check_refused(World *w, Handle h) {
    ASSERT(sm_get(&w->map, h) == NULL);
    ASSERT(!sm_kill(&w->map, h));
    ASSERT(!sm_recycle(&w->map, h));
    ASSERT(!sm_remove(&w->map, h));
}

static void check_world(World *w) {
    ASSERT(w->map.len == w->len); // freed slots are reused before new ones
    ASSERT(w->map.live == w->live);
    for (u32 i = 0; i < w->count; i++) {
        Issued *it = &w->all[i];
        if (it->state == LIVE) {
            ASSERT(sm_get(&w->map, it->h) == it->ptr); // never moves
            ASSERT(!sm_recycle(&w->map, it->h));
        } else if (it->state == KILLED) {
            ASSERT(sm_get(&w->map, it->h) == NULL);
            ASSERT(!sm_kill(&w->map, it->h));
            ASSERT(!sm_remove(&w->map, it->h));
        } else {
            check_refused(w, it->h);
        }
        if (it->state != GONE) // killed bytes stay put until recycled
            for (u32 b = 0; b < w->item_size; b++) ASSERT(it->ptr[b] == item_byte(it->value, b));
        check_refused(w, (Handle){it->h.idx, it->h.gen + 1});
        Handle later = {it->h.idx, it->h.gen + 2};
        if (!was_issued(w, later)) check_refused(w, later);
    }
    check_refused(w, (Handle){0});
    check_refused(w, (Handle){w->len, 1});
    check_refused(w, (Handle){UINT32_MAX, 1});

    u32    cursor = 0, seen = 0, last = 0;
    Handle h;
    while (sm_next(&w->map, &cursor, &h)) {
        ASSERT(seen == 0 || h.idx > last);
        ASSERT(sm_get(&w->map, h) != NULL);
        last = h.idx;
        seen++;
    }
    ASSERT(seen == w->live);
    ASSERT(sm_ok(&w->map));
}

static void do_add(World *w, bool deny) {
    // Blocks fill at 1 << SM_LOG2 slots and every doubling after that.
    bool full = w->len == 0 || (w->len >= (1u << SM_LOG2) && (w->len & (w->len - 1)) == 0);
    bool must_grow = w->free == 0 && full;
    u32  denied = w->tm.denied, blocks = w->tm.count;
    u8   value = (u8)(w->count * 31 + 1);
    _Alignas(64) u8 item[ITEM_MAX];
    for (u32 b = 0; b < w->item_size; b++) item[b] = item_byte(value, b);

    w->tm.deny = deny || !must_grow; // it must not even ask when there is room
    Handle h = sm_add(&w->map, item);
    w->tm.deny = false;

    if (must_grow && deny) {
        ASSERT(h.idx == 0 && h.gen == 0);
        ASSERT(w->tm.denied == denied + 1);
        return;
    }
    ASSERT(w->tm.denied == denied);
    ASSERT(w->tm.count == blocks + (must_grow ? 1 : 0));
    ASSERT(h.gen % 2 == 1);
    ASSERT(!was_issued(w, h));
    const u8 *p = sm_get(&w->map, h);
    ASSERT(p != NULL);
    ASSERT((uintptr_t)p % w->map.align == 0);
    for (u32 i = 0; i < w->count; i++) // must not overlap anything still in use
        if (w->all[i].state != GONE)
            ASSERT(p >= w->all[i].ptr + w->item_size || p + w->item_size <= w->all[i].ptr);
    if (w->free > 0) w->free--;
    else w->len++;
    w->live++;
    w->all[w->count++] = (Issued){h, LIVE, value, p};
}

static void do_kill(World *w, Issued *it) {
    ASSERT(sm_kill(&w->map, it->h));
    it->state = KILLED;
    w->live--;
}

static void went_away(World *w, Issued *it) {
    it->state = GONE;
    if (it->h.gen != UINT32_MAX) w->free++; // the last generation retires its slot
}

// Jumps a free slot to its last generation, which would take 4 billion steps to reach.
static void do_age(World *w) {
    if (w->map.free_head == SM_NONE) return;
    ASSERT(SM_LOG2 < 31);
    u32 idx = w->map.free_head, base = 0, chunk = 0;
    for (u32 size = 1u << SM_LOG2; idx >= base + size; chunk++) {
        base += size;
        if (chunk > 0) size *= 2;
    }
    ((Slot *)(void *)w->map.chunks[chunk])[idx - base].gen = UINT32_MAX - 1;
}

static void world_run(Pt *t, u32 size, u32 align, bool age) {
    static World w;
    w = (World){.item_size = size};
    sm_init(&w.map, (Allocator){test_alloc, test_free, &w.tm}, size, align);
    check_world(&w);
    while (pt_step(t)) {
        // Legal moves: add, add without memory, kill or remove a live item,
        // recycle a killed one. check_world tries the illegal ones every time.
        u32 moves = 2 + (age ? 1 : 0);
        for (u32 i = 0; i < w.count; i++) moves += w.all[i].state == LIVE ? 2 : w.all[i].state == KILLED;
        u32 move = pt_choose(t, moves);
        if (age && move-- == 0) {
            do_age(&w);
        } else if (move < 2) {
            if (w.count < ISSUED_MAX) do_add(&w, move == 1);
        } else {
            move -= 2;
            for (u32 i = 0; i < w.count; i++) {
                Issued *it = &w.all[i];
                u32     n = it->state == LIVE ? 2 : it->state == KILLED;
                if (move >= n) { move -= n; continue; }
                if (it->state == KILLED) {
                    ASSERT(sm_recycle(&w.map, it->h));
                    went_away(&w, it);
                } else if (move == 0) {
                    do_kill(&w, it);
                } else {
                    ASSERT(sm_remove(&w.map, it->h));
                    w.live--;
                    went_away(&w, it);
                }
                break;
            }
        }
        check_world(&w);
    }
    sm_destroy(&w.map);
    ASSERT(w.tm.count == 0);
}

static void slotmap_12(Pt *t) { world_run(t, 12, 4, false); }
static void slotmap_random(Pt *t) {
    static const u32 size[] = {12, 1, 64, ITEM_MAX}, align[] = {4, 1, 64, 16};
    u32              i = pt_choose(t, 4);
    world_run(t, size[i], align[i], true);
}

// ---------------------------------------------------------------- slot map in an arena, typed

typedef struct { u32 id; f32 pos[4]; } Thing;
SLOT_MAP(Thing, ThingMap, things)

static void slotmap_in_arena(Pt *t) {
    static _Alignas(16) u8 mem[4096];
    size_t   cap = 1 + pt_choose(t, sizeof mem);
    Arena    a;
    ThingMap m;
    Handle   h[512], again;
    u32      n = 0, cursor = 0, seen = 0;
    arena_init(&a, mem, cap);
    things_init(&m, arena_allocator(&a));
    for (;; n++) { // fill until the arena runs out
        ASSERT(n < 512);
        h[n] = things_add(&m, &(Thing){.id = n});
        if (h[n].gen == 0) break;
    }
    for (u32 i = 0; i < n; i++) ASSERT(things_get(&m, h[i])->id == i);
    while (things_next(&m, &cursor, &again)) { // removing while looping is allowed
        ASSERT(things_get(&m, again)->id == seen);
        if (seen % 2) ASSERT(things_remove(&m, again));
        else ASSERT(things_kill(&m, again) && things_recycle(&m, again));
        seen++;
    }
    ASSERT(seen == n);
    for (u32 i = 0; i < n; i++) ASSERT(things_add(&m, &(Thing){.id = i}).gen == 3);
    things_destroy(&m);
}

// ---------------------------------------------------------------- arena vs model

static void arena_model(Pt *t) {
    static _Alignas(16) u8 mem[8192 + 16];
    struct { u8 *ptr; size_t size; u8 value; } got[PT_MAX];
    static const u32 sizes[] = {1, 7, 8, 12, 64, 300};
    size_t base = 16 * pt_choose(t, 2), cap = 64 + pt_choose(t, 8192 - 63);
    size_t end = 0, peak = 0; // end: where the next piece may start
    u32    n = 0;
    Arena  a;
    arena_init(&a, mem + base, cap);
    while (pt_step(t)) {
        u32 move = pt_choose(t, 16);
        if (move == 0) {
            arena_reset(&a);
            n = 0, end = 0;
        } else {
            size_t align = (size_t)1 << pt_choose(t, 9), pad = 0;
            size_t real = align < 8 ? 8 : align;
            while (((uintptr_t)a.base + end + pad) % real != 0) pad++;
            size_t room = end + pad < cap ? cap - end - pad : 0;
            size_t size = sizes[pt_choose(t, 6)];
            if (move == 1 && room > 0) size = room;     // exact fill
            if (move == 2) size = room + 1;             // one too many
            if (move == 3) size = SIZE_MAX - pt_choose(t, 64);
            u8 *p = arena_alloc(&a, size, align);
            ASSERT((p != NULL) == (size <= room));
            if (p != NULL) {
                ASSERT(p == a.base + end + pad); // aligned, in bounds, after the last piece
                for (size_t i = 0; i < size; i++) ASSERT(p[i] == 0);
                memset(p, (int)(n + 1) & 0xFF, size);
                got[n].ptr = p, got[n].size = size, got[n].value = (u8)(n + 1);
                n++;
                end = end + pad + size + 16;
                if (end > cap) end = cap;
                if (end > peak) peak = end;
            }
        }
        ASSERT(a.used == end);
        ASSERT(a.peak == peak);
        for (u32 i = 0; i < n; i++)
            for (size_t b = 0; b < got[i].size; b++) ASSERT(got[i].ptr[b] == got[i].value);
    }
    arena_reset(&a);
    ASSERT(arena_alloc_array(&a, SIZE_MAX / 4 + 2, 4, 4) == NULL); // count * size wraps around to 4
}

// ---------------------------------------------------------------- crashes on purpose

static _Alignas(16) u8 crash_mem[4096];

static Arena crash_arena(void) {
    Arena a;
    arena_init(&a, crash_mem, sizeof crash_mem);
    return a;
}
static void bad_align(void) { Arena a = crash_arena(); arena_alloc(&a, 8, 3); }
static void zero_size(void) { Arena a = crash_arena(); arena_alloc(&a, 0, 8); }
static void broken_list(void) {
    Arena    a = crash_arena();
    ThingMap m;
    things_init(&m, arena_allocator(&a));
    Handle h = things_add(&m, &(Thing){0});
    things_remove(&m, h);
    m.raw.free_head = 1000000;
    things_add(&m, &(Thing){0});
}

#ifdef HAS_ASAN
static volatile u8 sink;
static void arena_last_byte(void) { Arena a = crash_arena(); u8 *p = arena_alloc(&a, 13, 1); sink = p[12]; }
static void arena_overrun(void) { Arena a = crash_arena(); u8 *p = arena_alloc(&a, 13, 1); sink = p[13]; }
static void arena_after_reset(void) {
    Arena a = crash_arena();
    u8   *p = arena_alloc(&a, 13, 1);
    arena_reset(&a);
    sink = p[12];
}
static u8 *thing_bytes(ThingMap *m, Arena *a, Handle *h) {
    *a = crash_arena();
    things_init(m, arena_allocator(a));
    *h = things_add(m, &(Thing){0});
    return (u8 *)things_get(m, *h);
}
static void item_killed(void) {
    ThingMap m; Arena a; Handle h; u8 *p = thing_bytes(&m, &a, &h);
    things_kill(&m, h);
    sink = p[sizeof(Thing) - 1];
}
static void item_recycled(void) {
    ThingMap m; Arena a; Handle h; u8 *p = thing_bytes(&m, &a, &h);
    things_remove(&m, h);
    sink = p[sizeof(Thing) - 1]; // the tail byte, which ASan can miss
}
static void item_overrun(void) {
    ThingMap m; Arena a; Handle h; u8 *p = thing_bytes(&m, &a, &h);
    sink = p[sizeof(Thing)];
}
static void item_destroyed(void) {
    ThingMap m; Arena a; Handle h; u8 *p = thing_bytes(&m, &a, &h);
    things_destroy(&m);
    sink = p[0];
}
#endif

// ----------------------------------------------------------------

static const struct { const char *name; PtFn *fn; u32 mode, steps; u64 cases; } tests[] = {
    {"slotmap_every_sequence", slotmap_12, PT_ALL, 8, 0},
    {"slotmap_random", slotmap_random, PT_SEED, 60, 3000},
    {"slotmap_in_arena", slotmap_in_arena, PT_SEED, 0, 3000},
    {"arena_random", arena_model, PT_SEED, 60, 5000},
};
#define TESTS (sizeof tests / sizeof *tests)

static const struct { const char *name; void (*fn)(void); const char *expect; } crashes[] = {
    {"crash: bad alignment", bad_align, "assertion failed: (align & (align - 1)) == 0"},
    {"crash: zero size", zero_size, "assertion failed: size > 0"},
    {"crash: broken free list", broken_list, "assertion failed: idx < m->len"},
#ifdef HAS_ASAN
    {"fine:  arena last byte", arena_last_byte, NULL},
    {"crash: arena overrun", arena_overrun, "use-after-poison"},
    {"crash: arena after reset", arena_after_reset, "use-after-poison"},
    {"fine:  killed item", item_killed, NULL},
    {"crash: recycled item", item_recycled, "use-after-poison"},
    {"crash: item overrun", item_overrun, "use-after-poison"},
    {"crash: destroyed map", item_destroyed, "use-after-poison"},
#endif
};
#define CRASHES (sizeof crashes / sizeof *crashes)

static int replay(char *list) {
    Pt   *t = pt_new();
    char *name = strsep(&list, " ");
    for (char *n; (n = strsep(&list, " ")) != NULL && t->len < PT_MAX;) t->val[t->len++] = (u32)strtoul(n, NULL, 10);
    for (size_t i = 0; i < TESTS; i++) {
        if (strcmp(tests[i].name, name) != 0) continue;
        bool fails = pt_replay_fails(t, tests[i].fn, false);
        printf("%s\n", fails ? "still fails" : "passes now");
        return fails;
    }
    printf("no test called %s\n", name);
    return 2;
}

// test                     run everything
// test soak [first seed]   random tests with new seeds until stopped
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (getenv("PT_REPLAY") != NULL) return replay(strdup(getenv("PT_REPLAY")));
    if (argc > 1 && strcmp(argv[1], "soak") == 0) {
        u64 seed = argc > 2 ? strtoull(argv[2], NULL, 10) : (u64)time(NULL) * 1000000;
        for (;; seed += 1000000) {
            printf("seed %llu\n", (unsigned long long)seed);
            for (size_t i = 0; i < TESTS; i++)
                if (tests[i].mode == PT_SEED && !pt_run(tests[i].name, tests[i].fn, PT_SEED, tests[i].steps, tests[i].cases * 10, seed)) return 1;
        }
    }
    bool fast = getenv("PT_FAST") != NULL; // stop at the first failure
    u32  failed = 0;
    for (size_t i = 0; i < CRASHES && !(fast && failed); i++) failed += !pt_crash(crashes[i].name, crashes[i].fn, crashes[i].expect);
    for (size_t i = 0; i < TESTS && !(fast && failed); i++) failed += !pt_run(tests[i].name, tests[i].fn, tests[i].mode, tests[i].steps, tests[i].cases, 1);
    printf(failed ? "%u FAILED\n" : "all passed\n", failed);
    return failed != 0;
}
