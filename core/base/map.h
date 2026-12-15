/*
 * base/map.h — a hash table from text keys to pointers.
 *
 * Symbol tables, rule catalogs and lookups by name all need "find the thing called X"
 * quickly. Map answers that and also remembers the order in which keys were first added:
 * the Python version relies on dicts keeping insertion order, and the C version has to
 * produce the same output, in the same order, to be compared with it.
 *
 * Keys are not copied: each key's text must live at least as long as the map (in practice,
 * it comes from the same arena). Values are pointers chosen by the caller and cannot be
 * nullptr, because map_get uses nullptr to say "not found".
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    Str key;
    void *value;
    uint64_t hash;
} MapEntry;

typedef struct {
    Vec entries;            /* MapEntry, in insertion order: iterate over this */
    uint32_t *slots;        /* index into entries + 1; 0 marks an empty slot */
    size_t slot_count;      /* always a power of two */
} Map;

void map_init(Map *map, Arena *arena);

/* The value stored under `key`, or nullptr if there is none. */
void *map_get(const Map *map, Str key);

/* Stores `value` under `key`, replacing the old value if the key exists (it keeps its
   original position in the order). */
void map_put(Map *map, Str key, void *value);
