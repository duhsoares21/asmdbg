/*
 * base/intern.c — open addressing with linear probing over the numbers of the records.
 */
#include "base/intern.h"

#include <string.h>

constexpr size_t FIRST_SLOTS = 64;

void intern_init(Intern *intern, Arena *arena, size_t record_size) {
    vec_init(&intern->records, arena, record_size);
    intern->slot_count = FIRST_SLOTS;
    intern->slots = arena_alloc(arena, FIRST_SLOTS * sizeof(uint32_t));
}

/* FNV-1a, with a final mix because the slot is taken from the low bits. */
static uint64_t hash_of(const void *record, size_t size) {
    const unsigned char *bytes = record;
    uint64_t hash = 0xcbf29ce484222325;
    for (size_t i = 0; i < size; i++) {
        hash = (hash ^ bytes[i]) * 0x100000001b3;
    }
    return hash ^ (hash >> 32);
}

/* The slot that holds `record`, or the empty one where it belongs. */
static size_t find_slot(const Intern *intern, const void *record) {
    size_t mask = intern->slot_count - 1;
    size_t slot = (size_t)hash_of(record, intern->records.item_size) & mask;
    while (intern->slots[slot] != 0
           && memcmp(intern_at(intern, intern->slots[slot] - 1), record,
                     intern->records.item_size) != 0) {
        slot = (slot + 1) & mask;
    }
    return slot;
}

static void grow(Intern *intern) {
    intern->slot_count *= 2;
    intern->slots = arena_alloc(intern->records.arena, intern->slot_count * sizeof(uint32_t));
    for (size_t i = 0; i < intern->records.count; i++) {
        intern->slots[find_slot(intern, vec_at(&intern->records, i))] = (uint32_t)i + 1;
    }
}

uint32_t intern_put(Intern *intern, const void *record, bool *is_new) {
    size_t slot = find_slot(intern, record);
    bool is_missing = intern->slots[slot] == 0;
    if (is_new != nullptr) {
        *is_new = is_missing;
    }
    if (!is_missing) {
        return intern->slots[slot] - 1;
    }
    memcpy(vec_push(&intern->records), record, intern->records.item_size);
    uint32_t number = (uint32_t)intern->records.count - 1;
    intern->slots[slot] = number + 1;
    if (intern->records.count * 2 > intern->slot_count) {
        grow(intern);
    }
    return number;
}

const void *intern_at(const Intern *intern, uint32_t number) {
    return vec_at(&intern->records, number);
}
