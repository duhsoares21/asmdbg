/*
 * timeflow/screens.c — see screens.h.
 */
#include "timeflow/screens.h"

#include <string.h>

constexpr size_t SLAB_BYTES = 8u << 20;

void tf_screens_init(TfScreens *screens, size_t budget) {
    memset(screens, 0, sizeof *screens);
    arena_init(&screens->arena, 64 * 1024);
    screens->budget = budget;
    vec_init(&screens->slabs, &screens->arena, sizeof(TfSlab));
    vec_init(&screens->captures, &screens->arena, sizeof(TfCapture));
}

void tf_screens_free(TfScreens *screens) {
    for (size_t i = screens->first_slab; i < screens->slabs.count; i++) {
        arena_free(&((TfSlab *)vec_at(&screens->slabs, i))->arena);
    }
    arena_free(&screens->arena);
    memset(screens, 0, sizeof *screens);
}

size_t tf_screens_count(const TfScreens *screens) {
    return screens->captures.count - screens->first_capture;
}

const TfCapture *tf_screens_at(const TfScreens *screens, size_t index) {
    return vec_at(&screens->captures, screens->first_capture + index);
}

const TfCapture *tf_screens_last(const TfScreens *screens) {
    size_t count = tf_screens_count(screens);
    return count > 0 ? tf_screens_at(screens, count - 1) : nullptr;
}

const TfCapture *tf_screens_find(const TfScreens *screens, uint64_t frame) {
    size_t low = 0;
    size_t high = tf_screens_count(screens);
    while (low < high) {        /* first capture after `frame` */
        size_t middle = low + (high - low) / 2;
        if (tf_screens_at(screens, middle)->frame <= frame) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low > 0 ? tf_screens_at(screens, low - 1) : nullptr;
}

/* Moves the kept items of `vec` (from `*first`) to its start once the dropped ones are the
   larger part, so the list does not grow for ever. */
static void compact(Vec *vec, size_t *first) {
    if (*first < 1024 || *first * 2 < vec->count) {
        return;
    }
    size_t kept = vec->count - *first;
    memmove(vec->items, (char *)vec->items + *first * vec->item_size, kept * vec->item_size);
    vec->count = kept;
    *first = 0;
}

static void drop_oldest_slab(TfScreens *screens) {
    TfSlab *oldest = vec_at(&screens->slabs, screens->first_slab);
    while (screens->first_capture < screens->captures.count) {
        const TfCapture *capture = vec_at(&screens->captures, screens->first_capture);
        if (capture->slab != oldest->number) {
            break;
        }
        screens->first_capture += 1;
        screens->dropped += 1;
    }
    screens->used -= oldest->used;
    arena_free(&oldest->arena);
    screens->first_slab += 1;
    compact(&screens->slabs, &screens->first_slab);
    compact(&screens->captures, &screens->first_capture);
}

bool tf_screens_add(TfScreens *screens, uint64_t frame, uint32_t milliseconds, uint32_t width,
                    uint32_t height, Str data) {
    if (data.length > screens->budget) {
        return false;
    }
    size_t slab_count = screens->slabs.count - screens->first_slab;
    TfSlab *slab = slab_count > 0 ? vec_at(&screens->slabs, screens->slabs.count - 1) : nullptr;
    if (slab == nullptr || slab->used + data.length > SLAB_BYTES) {
        slab = vec_push(&screens->slabs);
        size_t block = data.length > SLAB_BYTES ? data.length : SLAB_BYTES;
        if (block > screens->budget) {
            block = screens->budget;
        }
        arena_init(&slab->arena, block);
        slab->number = screens->next_slab++;
    }
    while (screens->used + data.length > screens->budget
           && screens->slabs.count - screens->first_slab > 1) {
        drop_oldest_slab(screens);
    }
    slab = vec_at(&screens->slabs, screens->slabs.count - 1);
    char *bytes = arena_alloc(&slab->arena, data.length);
    memcpy(bytes, data.data, data.length);
    slab->used += data.length;
    screens->used += data.length;
    TfCapture *capture = vec_push(&screens->captures);
    *capture = (TfCapture){ .frame = frame, .milliseconds = milliseconds, .width = width,
                            .height = height, .slab = slab->number,
                            .data = { bytes, data.length } };
    return true;
}
