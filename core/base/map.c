/*
 * base/map.c — open addressing with linear probing over an insertion-ordered entry list.
 *
 * The entries live in a Vec, in the order they were added. The slot array only holds
 * indexes into that Vec: a key's hash picks a starting slot, and the search walks forward
 * until it finds the key or an empty slot. The slot array is kept at most half full, which
 * keeps those walks short; when it would pass that, it doubles and every entry is placed
 * again. Nothing is ever removed, so there are no deleted-slot markers to handle.
 */
#include "base/map.h"

#include <assert.h>

/* FNV-1a: short, well known, and good enough for identifiers and file paths. */
static uint64_t hash_key(Str key) {
    uint64_t hash = 14695981039346656037u;
    for (size_t i = 0; i < key.length; i++) {
        hash ^= (unsigned char)key.data[i];
        hash *= 1099511628211u;
    }
    return hash;
}

/* The slot holding `key`, or the empty slot where it would go. */
static size_t find_slot(const Map *map, Str key, uint64_t hash) {
    size_t mask = map->slot_count - 1;
    size_t slot = (size_t)hash & mask;
    while (map->slots[slot] != 0) {
        const MapEntry *entry = vec_at(&map->entries, map->slots[slot] - 1);
        if (entry->hash == hash && str_equal(entry->key, key)) {
            break;
        }
        slot = (slot + 1) & mask;
    }
    return slot;
}

static void resize_slots(Map *map, size_t slot_count) {
    map->slot_count = slot_count;
    map->slots = arena_alloc(map->entries.arena, slot_count * sizeof(uint32_t));
    for (size_t index = 0; index < map->entries.count; index++) {
        const MapEntry *entry = vec_at(&map->entries, index);
        size_t slot = find_slot(map, entry->key, entry->hash);
        map->slots[slot] = (uint32_t)(index + 1);
    }
}

void map_init(Map *map, Arena *arena) {
    vec_init(&map->entries, arena, sizeof(MapEntry));
    map->slots = nullptr;
    map->slot_count = 0;
}

void *map_get(const Map *map, Str key) {
    if (map->slot_count == 0) {
        return nullptr;
    }
    size_t slot = find_slot(map, key, hash_key(key));
    if (map->slots[slot] == 0) {
        return nullptr;
    }
    const MapEntry *entry = vec_at(&map->entries, map->slots[slot] - 1);
    return entry->value;
}

void map_put(Map *map, Str key, void *value) {
    assert(value != nullptr);
    if ((map->entries.count + 1) * 2 > map->slot_count) {
        resize_slots(map, map->slot_count == 0 ? 16 : map->slot_count * 2);
    }

    uint64_t hash = hash_key(key);
    size_t slot = find_slot(map, key, hash);
    if (map->slots[slot] != 0) {
        MapEntry *existing = vec_at(&map->entries, map->slots[slot] - 1);
        existing->value = value;
        return;
    }

    MapEntry *entry = vec_push(&map->entries);
    *entry = (MapEntry){ .key = key, .value = value, .hash = hash };
    map->slots[slot] = (uint32_t)map->entries.count;
}
