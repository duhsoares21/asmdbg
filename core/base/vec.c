/*
 * base/vec.c — a growing array whose capacity doubles when it fills up.
 */
#include "base/vec.h"

#include <assert.h>

void vec_init(Vec *vec, Arena *arena, size_t item_size) {
    assert(item_size > 0);
    *vec = (Vec){ .arena = arena, .item_size = item_size };
}

void *vec_push(Vec *vec) {
    if (vec->count == vec->capacity) {
        size_t capacity = vec->capacity == 0 ? 8 : vec->capacity * 2;
        vec->items = arena_grow(vec->arena, vec->items, vec->capacity * vec->item_size,
                                capacity * vec->item_size);
        vec->capacity = capacity;
    }
    vec->count += 1;
    return vec_at(vec, vec->count - 1);
}

void *vec_at(const Vec *vec, size_t index) {
    assert(index < vec->count);
    return (unsigned char *)vec->items + index * vec->item_size;
}
