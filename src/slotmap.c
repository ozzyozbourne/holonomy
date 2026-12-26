#include "slotmap.h"
#include <sanitizer/asan_interface.h>
#include <string.h>

// Chunk 0 holds slots [0, 2^L). Chunk k holds [2^(L+k-1), 2^(L+k)), where L = SM_LOG2.
typedef struct { u32 chunk, offset; } Place;

static Place place(u32 idx) {
    ASSERT(idx < SM_MAX_SLOTS);
    if (idx < (1u << SM_LOG2)) return (Place){0, idx};
    u32 top = 31 - (u32)__builtin_clz(idx);
    return (Place){top - SM_LOG2 + 1, idx - (1u << top)};
}

static u32 chunk_slots(u32 chunk) {
    ASSERT(chunk < SM_CHUNKS);
    return chunk == 0 ? 1u << SM_LOG2 : 1u << (SM_LOG2 + chunk - 1);
}

static size_t round_up(size_t n, size_t to) { return (n + to - 1) / to * to; }

// Rounded so every item starts on 8 bytes, the smallest piece ASan can track.
static size_t stride(const SlotMap *m) { return round_up(m->size, 8); }
static size_t chunk_align(const SlotMap *m) { return m->align > 8 ? m->align : 8; }
static size_t items_start(const SlotMap *m, u32 chunk) {
    return round_up(chunk_slots(chunk) * sizeof(Slot), chunk_align(m));
}
static size_t chunk_bytes(const SlotMap *m, u32 chunk) {
    return items_start(m, chunk) + chunk_slots(chunk) * stride(m);
}

static Slot *slot_at(const SlotMap *m, u32 idx) {
    ASSERT(idx < m->len);
    Place at = place(idx);
    return (Slot *)(void *)m->chunks[at.chunk] + at.offset;
}

static u8 *item_at(const SlotMap *m, u32 idx) {
    ASSERT(idx < m->len);
    Place at = place(idx);
    return m->chunks[at.chunk] + items_start(m, at.chunk) + at.offset * stride(m);
}

void sm_init(SlotMap *m, Allocator mem, size_t size, size_t align) {
    ASSERT(mem.alloc != NULL);
    ASSERT(mem.free != NULL);
    ASSERT(size > 0);
    ASSERT(size <= UINT32_MAX);
    ASSERT(align > 0);
    ASSERT((align & (align - 1)) == 0);
    ASSERT(size % align == 0);
    *m = (SlotMap){.mem = mem, .size = size, .align = align, .free_head = SM_NONE};
    ASSERT_SLOW(sm_ok(m));
}

void sm_destroy(SlotMap *m) {
    ASSERT_SLOW(sm_ok(m));
    for (u32 c = 0; c < SM_CHUNKS; c++) {
        if (m->chunks[c] == NULL) continue;
        ASAN_UNPOISON_MEMORY_REGION(m->chunks[c], chunk_bytes(m, c));
        m->mem.free(m->mem.ctx, m->chunks[c], chunk_bytes(m, c));
    }
    *m = (SlotMap){0};
}

// Makes sure slot m->len has memory behind it.
static bool grow(SlotMap *m) {
    if (m->len == SM_MAX_SLOTS) return false;
    u32 c = place(m->len).chunk;
    if (m->chunks[c] != NULL) return true;
    ASSERT(place(m->len).offset == 0);
    u8 *mem = m->mem.alloc(m->mem.ctx, chunk_bytes(m, c), chunk_align(m));
    if (mem == NULL) return false;
    ASSERT((uintptr_t)mem % chunk_align(m) == 0);
    ASAN_POISON_MEMORY_REGION(mem + items_start(m, c), chunk_slots(c) * stride(m));
    m->chunks[c] = mem;
    return true;
}

Handle sm_add(SlotMap *m, const void *item) {
    ASSERT(m->size > 0);
    ASSERT(item != NULL);
    u32   idx = m->free_head;
    Slot *s;
    if (idx != SM_NONE) {
        s = slot_at(m, idx);
        m->free_head = s->next;
        m->free--;
    } else {
        if (!grow(m)) return (Handle){0};
        idx = m->len++;
        s = slot_at(m, idx);
        s->gen = 0;
    }
    ASSERT(s->gen % 2 == 0);
    s->gen++;
    s->next = SM_LIVE;
    m->live++;
    u8 *p = item_at(m, idx);
    ASAN_UNPOISON_MEMORY_REGION(p, m->size);
    memcpy(p, item, m->size);
    ASSERT_SLOW(sm_ok(m));
    return (Handle){idx, s->gen};
}

void *sm_get(const SlotMap *m, Handle h) {
    if (h.gen % 2 == 0) return NULL;
    if (h.idx >= m->len) return NULL;
    const Slot *s = slot_at(m, h.idx);
    if (s->gen != h.gen) return NULL;
    ASSERT(s->next == SM_LIVE);
    return item_at(m, h.idx);
}

bool sm_kill(SlotMap *m, Handle h) {
    if (sm_get(m, h) == NULL) return false;
    Slot *s = slot_at(m, h.idx);
    s->gen++; // the last generation wraps to 0
    s->next = SM_KILLED;
    m->live--;
    m->killed++;
    ASSERT(sm_get(m, h) == NULL);
    ASSERT_SLOW(sm_ok(m));
    return true;
}

bool sm_recycle(SlotMap *m, Handle h) {
    if (h.gen % 2 == 0) return false;
    if (h.idx >= m->len) return false;
    Slot *s = slot_at(m, h.idx);
    if (s->next != SM_KILLED) return false;
    if (s->gen != h.gen + 1) return false;
    ASAN_POISON_MEMORY_REGION(item_at(m, h.idx), stride(m));
    m->killed--;
    if (s->gen == 0) {
        s->next = SM_RETIRED; // reusing it would bring old handles back to life
        m->retired++;
    } else {
        s->next = m->free_head;
        m->free_head = h.idx;
        m->free++;
    }
    ASSERT_SLOW(sm_ok(m));
    return true;
}

bool sm_remove(SlotMap *m, Handle h) {
    if (!sm_kill(m, h)) return false;
    bool recycled = sm_recycle(m, h);
    ASSERT(recycled);
    return true;
}

bool sm_next(const SlotMap *m, u32 *cursor, Handle *out) {
    while (*cursor < m->len) {
        u32         idx = (*cursor)++;
        const Slot *s = slot_at(m, idx);
        if (s->next != SM_LIVE) continue;
        ASSERT(s->gen % 2 == 1);
        *out = (Handle){idx, s->gen};
        return true;
    }
    return false;
}

bool sm_ok(const SlotMap *m) {
    u32 live = 0, killed = 0, retired = 0, linked = 0;
    for (u32 i = 0; i < m->len; i++) {
        const Slot *s = slot_at(m, i);
        if ((s->gen % 2 == 1) != (s->next == SM_LIVE)) return false;
        if (s->next == SM_LIVE) live++;
        else if (s->next == SM_KILLED) killed++;
        else if (s->next == SM_RETIRED) retired++;
        if (s->next == SM_RETIRED && s->gen != 0) return false;
    }
    if (live != m->live || killed != m->killed || retired != m->retired) return false;

    // The free list must visit exactly the free slots. Counting stops a loop in it.
    for (u32 i = m->free_head; i != SM_NONE; i = slot_at(m, i)->next) {
        if (i >= m->len || linked == m->free) return false;
        if (slot_at(m, i)->gen % 2 == 1 || slot_at(m, i)->gen == 0) return false;
        linked++;
    }
    return linked == m->free && live + killed + retired + linked == m->len;
}
