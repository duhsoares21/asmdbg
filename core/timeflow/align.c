/*
 * timeflow/align.c — two sequences lined up. See timeflow/align.h.
 */
#include "timeflow/align.h"

static void push(Vec *columns, int64_t a, int64_t b) {
    TfAlignColumn *column = vec_push(columns);
    column->a = a;
    column->b = b;
}

/* Whether a[i..] and b[j..] agree for TF_ALIGN_MATCH keys (or up to the end of either, when
   that end comes first and is the end of both). */
static bool agree(const uint64_t *a, size_t a_count, size_t i, const uint64_t *b,
                  size_t b_count, size_t j) {
    for (size_t k = 0; k < TF_ALIGN_MATCH; k++) {
        bool a_ends = i + k >= a_count;
        bool b_ends = j + k >= b_count;
        if (a_ends || b_ends) {
            return k > 0 && a_ends && b_ends;
        }
        if (a[i + k] != b[j + k]) {
            return false;
        }
    }
    return true;
}

/* The nearest place where both agree again: how many keys to skip in each. */
static bool resync(const uint64_t *a, size_t a_count, size_t i, const uint64_t *b,
                   size_t b_count, size_t j, size_t *skip_a, size_t *skip_b) {
    for (size_t distance = 1; distance <= 2 * TF_ALIGN_WINDOW; distance++) {
        for (size_t da = 0; da <= distance; da++) {
            size_t db = distance - da;
            if (da > TF_ALIGN_WINDOW || db > TF_ALIGN_WINDOW || i + da >= a_count
                || j + db >= b_count) {
                continue;
            }
            if (agree(a, a_count, i + da, b, b_count, j + db)) {
                *skip_a = da;
                *skip_b = db;
                return true;
            }
        }
    }
    return false;
}

void tf_align(Arena *arena, const uint64_t *a, size_t a_count, const uint64_t *b,
              size_t b_count, Vec *columns) {
    vec_init(columns, arena, sizeof(TfAlignColumn));
    size_t i = 0;
    size_t j = 0;
    while (i < a_count && j < b_count) {
        if (a[i] == b[j]) {
            push(columns, (int64_t)i++, (int64_t)j++);
            continue;
        }
        size_t skip_a;
        size_t skip_b;
        if (!resync(a, a_count, i, b, b_count, j, &skip_a, &skip_b)) {
            push(columns, (int64_t)i++, -1);
            push(columns, -1, (int64_t)j++);
            continue;
        }
        for (size_t k = 0; k < skip_a; k++) {
            push(columns, (int64_t)i++, -1);
        }
        for (size_t k = 0; k < skip_b; k++) {
            push(columns, -1, (int64_t)j++);
        }
    }
    while (i < a_count) {
        push(columns, (int64_t)i++, -1);
    }
    while (j < b_count) {
        push(columns, -1, (int64_t)j++);
    }
}
