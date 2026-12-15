/*
 * base/arena.c — a list of blocks handing out memory front to back.
 *
 * Allocations are taken from the end of the current block. When it has no room, a new block
 * becomes current and the rest of the old one is left unused: simple, and the waste is small
 * because blocks are large compared with typical allocations. An allocation bigger than the
 * block size gets a block of its own.
 */
#include "base/arena.h"

#include <assert.h>
#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ArenaBlock {
    ArenaBlock *previous;
    size_t capacity;
    size_t used;
    size_t last_allocation;  /* offset of the most recent allocation, for arena_grow */
    alignas(max_align_t) unsigned char memory[];
};

static size_t align_up(size_t size) {
    size_t alignment = alignof(max_align_t);
    return (size + alignment - 1) & ~(alignment - 1);
}

static void add_block(Arena *arena, size_t minimum_capacity) {
    size_t capacity = minimum_capacity > arena->block_size ? minimum_capacity : arena->block_size;
    ArenaBlock *block = malloc(sizeof(ArenaBlock) + capacity);
    if (block == nullptr) {
        fprintf(stderr, "asmdbg-core: out of memory (asked for %zu bytes)\n", capacity);
        abort();
    }
    block->previous = arena->current;
    block->capacity = capacity;
    block->used = 0;
    block->last_allocation = 0;
    arena->current = block;
}

void arena_init(Arena *arena, size_t block_size) {
    assert(block_size > 0);
    arena->current = nullptr;
    arena->block_size = block_size;
}

void *arena_alloc(Arena *arena, size_t size) {
    size_t aligned_size = align_up(size);
    ArenaBlock *block = arena->current;
    if (block == nullptr || block->capacity - block->used < aligned_size) {
        add_block(arena, aligned_size);
        block = arena->current;
    }

    unsigned char *memory = block->memory + block->used;
    block->last_allocation = block->used;
    block->used += aligned_size;
    memset(memory, 0, size);
    return memory;
}

void *arena_grow(Arena *arena, void *memory, size_t old_size, size_t new_size) {
    assert(new_size >= old_size);
    ArenaBlock *block = arena->current;
    bool is_last_allocation = block != nullptr && memory == block->memory + block->last_allocation;
    if (is_last_allocation && block->capacity - block->last_allocation >= align_up(new_size)) {
        block->used = block->last_allocation + align_up(new_size);
        memset((unsigned char *)memory + old_size, 0, new_size - old_size);
        return memory;
    }

    void *moved = arena_alloc(arena, new_size);
    if (old_size > 0) {
        memcpy(moved, memory, old_size);
    }
    return moved;
}

void arena_free(Arena *arena) {
    ArenaBlock *block = arena->current;
    while (block != nullptr) {
        ArenaBlock *previous = block->previous;
        free(block);
        block = previous;
    }
    arena->current = nullptr;
}
