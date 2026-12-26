#!/bin/bash
# Plants one bug at a time in a copy of src/ and checks that the tests fail.
# Fails if a bug survives, changes nothing, or doesn't compile. Run: build.sh mutants
set -uo pipefail

# file | what the bug is | sed command that plants it
LIST='
slotmap.c|kill keeps the generation|s/    s->gen++; \/\/ the last.*//
slotmap.c|get ignores the generation|s/if (s->gen != h.gen) return NULL;//
slotmap.c|get ignores the length|s/if (h.idx >= m->len) return NULL;//
slotmap.c|get accepts dead generations|s/if (h.gen % 2 == 0) return NULL;//
slotmap.c|recycle ignores the generation|s/if (s->gen != h.gen + 1) return false;//
slotmap.c|recycle ignores the state|s/if (s->next != SM_KILLED) return false;//
slotmap.c|recycle ignores the length|/^bool sm_recycle/,/^}/s/if (h.idx >= m->len) return false;//
slotmap.c|used-up slots are reused|s/if (s->gen == 0) {/if (false) {/
slotmap.c|every slot is retired|s/if (s->gen == 0) {/if (true) {/
slotmap.c|freed slots are lost|s/        m->free_head = h.idx;//
slotmap.c|free list loses its tail|s/s->next = m->free_head;/s->next = SM_NONE;/
slotmap.c|add keeps the free list head|s/        m->free_head = s->next;//
slotmap.c|new slot has a leftover generation|s/        s->gen = 0;//
slotmap.c|remove does not recycle|s/bool recycled = sm_recycle(m, h);/bool recycled = true;/
slotmap.c|add ignores running out of memory|s/if (!grow(m)) return (Handle){0};/grow(m);/
slotmap.c|grow replaces an existing block|s/if (m->chunks\[c\] != NULL) return true;//
slotmap.c|items overlap|s/at.offset \* stride(m)/at.offset * (stride(m) - 1)/
slotmap.c|slots overlap the items|s/return round_up(chunk_slots(chunk) \* sizeof(Slot), chunk_align(m));/return 0;/
slotmap.c|big alignment ignored|s/return m->align > 8 ? m->align : 8;/return 8;/
slotmap.c|add copies one byte too few|s/memcpy(p, item, m->size);/memcpy(p, item, m->size - 1);/
slotmap.c|loop skips the first slot|s/u32         idx = (\*cursor)++;/u32 idx = ++(*cursor); if (idx >= m->len) return false;/
slotmap.c|loop visits dead items|s/if (s->next != SM_LIVE) continue;//
slotmap.c|destroy leaks a block|s/for (u32 c = 0; c < SM_CHUNKS; c++) {/for (u32 c = 1; c < SM_CHUNKS; c++) {/
slotmap.c|recycle does not poison|/^bool sm_recycle/,/^}/s/ASAN_POISON_MEMORY_REGION(.*//
arena.c|alignment ignored|s/(size_t)(-next & (align - 1))/0/
arena.c|one byte too many allowed|s/if (size > a->cap - start)/if (size > a->cap - start + 1)/
arena.c|exact fill refused|s/if (size > a->cap - start)/if (size >= a->cap - start)/
arena.c|size check can overflow|s/if (size > a->cap - start)/if (start + size > a->cap)/
arena.c|no check after aligning|s/if (start > a->cap) return NULL;//
arena.c|no gap between pieces|s/: end + ARENA_GAP/: end/
arena.c|memory not zeroed|s/    memset(p, 0, size);//
arena.c|reset does not poison|/^void arena_reset/,/^}/s/ASAN_POISON_MEMORY_REGION(.*//
arena.c|reset keeps the used size|s/    a->used = 0;//
arena.c|peak not tracked|s/if (a->used > a->peak) a->peak = a->used;//
arena.c|array size can overflow|s/if (count > SIZE_MAX \/ size) return NULL;//
base.h|assertions do nothing|s/^#define ASSERT(x) .*/#define ASSERT(x) ((void)(x))/
'

DIR=bin/mutants
rm -rf "$DIR"; mkdir -p "$DIR"
export DIR FLAGS SRC PT_FAST=1

build() { # directory holding a src/ copy
    # Planted bugs may leave unused code behind, so warnings are off here.
    clang ${FLAGS/-Isrc/-I$1/src} -w $(for f in $SRC; do echo "$1/$f"; done) test/test.c -o "$1/test" 2> "$1/build.log"
}

try() {
    IFS='|' read -r n file name edit <<< "$1"
    d="$DIR/$n"; mkdir -p "$d"; cp -R src "$d/src"
    sed -i '' "$edit" "$d/src/$file"
    if cmp -s "src/$file" "$d/src/$file"; then echo "BAD       $name: changed nothing"; return; fi
    if ! build "$d"; then echo "BAD       $name: does not compile"; return; fi
    if "$d/test" > "$d/out.log" 2>&1; then echo "SURVIVED  $name"; return; fi
    echo "caught    $name"
}
export -f try build

mkdir -p "$DIR/none"; cp -R src "$DIR/none/src"
if ! build "$DIR/none" || ! "$DIR/none/test" > "$DIR/none/out.log" 2>&1; then
    echo "the tests must pass on the real code first; see $DIR/none"; exit 1
fi

# Number the bugs, then try several at once.
printf '%s\n' "$LIST" | grep . | awk '{print NR "|" $0}' | tr '\n' '\0' |
    xargs -0 -n 1 -P 6 bash -c 'try "$1"' _ > "$DIR/results"
sort "$DIR/results"
total=$(printf '%s\n' "$LIST" | grep -c .)
caught=$(grep -c '^caught' "$DIR/results")
echo "$caught of $total caught"
[ "$caught" = "$total" ]
