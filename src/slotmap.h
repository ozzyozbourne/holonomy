// Slot map: the main container. Adding an item returns a handle; looking up a
// handle whose item is gone safely returns NULL. Items never move, so a pointer
// stays good until its item is recycled.
//
// Freeing has two halves. kill makes the handle stop working at once, but the
// item's bytes stay put until recycle, for when something may still be reading
// them. remove does both.
//
// The map cannot tell that a handle came from a different map: don't mix them.
// Killing while looping with sm_next is fine. Items added while looping may or
// may not be visited.
#pragma once
#include "arena.h"

// Odd gen = live. {0} is never valid.
typedef struct { u32 idx, gen; } Handle;
_Static_assert(sizeof(Handle) == 8, "a handle is 8 bytes");

// The first block holds 1 << SM_LOG2 slots; each new block doubles the total.
#ifndef SM_LOG2
#define SM_LOG2 6
#endif
#define SM_CHUNKS    (32 - SM_LOG2)
#define SM_MAX_SLOTS (1u << 31)
_Static_assert(SM_LOG2 >= 0 && SM_LOG2 < 31, "SM_LOG2 out of range");

// Slot.next is the next free slot, or one of these.
#define SM_NONE    0xFFFFFFFFu // free, and last in the list
#define SM_LIVE    0xFFFFFFFEu
#define SM_KILLED  0xFFFFFFFDu // waiting for recycle
#define SM_RETIRED 0xFFFFFFFCu // generations used up, never reused
typedef struct { u32 gen, next; } Slot;

typedef struct {
    Allocator mem;
    size_t    size, align; // of one item
    u32       len;         // slots ever used
    u32       live, killed, free, retired;
    u32       free_head;
    u8       *chunks[SM_CHUNKS]; // each: its slots, then its items
} SlotMap;

void   sm_init(SlotMap *m, Allocator mem, size_t size, size_t align);
void   sm_destroy(SlotMap *m);
Handle sm_add(SlotMap *m, const void *item);  // copies item; {0} if out of memory
void  *sm_get(const SlotMap *m, Handle h);    // NULL if not live
bool   sm_kill(SlotMap *m, Handle h);         // false if not live
bool   sm_recycle(SlotMap *m, Handle h);      // false unless killed and not yet recycled
bool   sm_remove(SlotMap *m, Handle h);       // kill, then recycle
bool   sm_next(const SlotMap *m, u32 *cursor, Handle *out); // start with cursor = 0
bool   sm_ok(const SlotMap *m);               // slow: checks the whole map from inside

// A map of T with its own type and functions: SLOT_MAP(Marker, MarkerMap, markers)
// gives markers_add(MarkerMap *, const Marker *) and so on.
#define SM_FN static inline __attribute__((unused))
#define SLOT_MAP(T, Map, p)                                                              \
    typedef struct { SlotMap raw; } Map;                                                 \
    SM_FN void   p##_init(Map *m, Allocator a) { sm_init(&m->raw, a, sizeof(T), _Alignof(T)); } \
    SM_FN void   p##_destroy(Map *m) { sm_destroy(&m->raw); }                            \
    SM_FN Handle p##_add(Map *m, const T *item) { return sm_add(&m->raw, item); }        \
    SM_FN T     *p##_get(const Map *m, Handle h) { return sm_get(&m->raw, h); }          \
    SM_FN bool   p##_kill(Map *m, Handle h) { return sm_kill(&m->raw, h); }              \
    SM_FN bool   p##_recycle(Map *m, Handle h) { return sm_recycle(&m->raw, h); }        \
    SM_FN bool   p##_remove(Map *m, Handle h) { return sm_remove(&m->raw, h); }          \
    SM_FN bool   p##_next(const Map *m, u32 *cursor, Handle *out) { return sm_next(&m->raw, cursor, out); }
