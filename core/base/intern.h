/*
 * base/intern.h — a set of distinct fixed-size records, each named by a number.
 *
 * A search over many states meets the same state again and again. Interning gives every
 * distinct record the number of its first appearance (0, 1, 2...), so that comparing two
 * records is comparing two numbers, and a record that holds other records holds their
 * numbers. Records are compared byte by byte: padding must be zeroed by the caller.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/vec.h"

typedef struct {
    Vec records;            /* in order of number */
    uint32_t *slots;        /* number + 1; 0 marks an empty slot */
    size_t slot_count;      /* always a power of two */
} Intern;

void intern_init(Intern *intern, Arena *arena, size_t record_size);

/* The number of `record`, copied into the set if it was not there; `is_new` (may be nullptr)
   tells which. */
uint32_t intern_put(Intern *intern, const void *record, bool *is_new);

/* The record of a number; valid until the next intern_put. */
const void *intern_at(const Intern *intern, uint32_t number);
