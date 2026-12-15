/*
 * base/vec.h — a list that grows, for items of any one type.
 *
 * C has no generic containers, so Vec stores items as raw bytes of a fixed size and the
 * caller says what type they are when reading them back:
 *
 *     Vec findings;
 *     vec_init(&findings, arena, sizeof(Finding));
 *     Finding *finding = vec_push(&findings);
 *     finding->line = 12;
 *     ...
 *     Finding *all = findings.items;     (all[0] .. all[findings.count - 1])
 *
 * The memory comes from the arena given to vec_init and lives as long as it. Growing moves
 * the items, so a pointer into a Vec is valid only until the next vec_push.
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"

typedef struct {
    Arena *arena;
    void *items;
    size_t count;
    size_t capacity;
    size_t item_size;
} Vec;

void vec_init(Vec *vec, Arena *arena, size_t item_size);

/* Adds a zeroed item at the end and returns it for the caller to fill in. */
void *vec_push(Vec *vec);

/* The item at `index`, which must be below `count`. */
void *vec_at(const Vec *vec, size_t index);
