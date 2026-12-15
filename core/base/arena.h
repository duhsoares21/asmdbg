/*
 * base/arena.h — memory that is released all at once.
 *
 * Every allocation in asmdbg comes from an arena whose lifetime matches a piece of work:
 * the whole program, one debug session, one analysis run or one JSON request. Nothing is
 * freed individually, so there are no leaks to hunt and no double frees; when the work ends,
 * its arena is freed and everything taken from it disappears together.
 *
 * This file and arena.c are the only places in the core that call malloc and free.
 */
#pragma once

#include <stddef.h>

typedef struct ArenaBlock ArenaBlock;

typedef struct {
    ArenaBlock *current;    /* block that new allocations come from */
    size_t block_size;      /* size of each new block, unless one allocation is larger */
} Arena;

/* Prepares an empty arena; no memory is taken until the first allocation. */
void arena_init(Arena *arena, size_t block_size);

/* Returns `size` zeroed bytes aligned for any type. Never fails: running out of memory
   aborts the program, because the core cannot do anything useful without it. */
void *arena_alloc(Arena *arena, size_t size);

/* Makes room for `new_size` bytes where `old_size` bytes at `memory` were in use, keeping
   their contents; the bytes past `old_size` are zeroed. When `memory` is the arena's most
   recent allocation it grows in place; otherwise the bytes move to a new place and the old
   copy stays unused until the arena is freed. `memory` may be nullptr when `old_size` is 0. */
void *arena_grow(Arena *arena, void *memory, size_t old_size, size_t new_size);

/* Releases every block. All pointers taken from the arena become invalid. */
void arena_free(Arena *arena);
