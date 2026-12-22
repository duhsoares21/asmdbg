/*
 * timeflow/align.h — lines two sequences up, so two passes through the same code can be read
 * side by side: what both executed in the same column, and what only one of them executed
 * in a column of its own, with a gap in the other.
 *
 * The items are keys (the address of each block executed, in timeflow/compare). Equal keys
 * at the two cursors go into one column. On a difference the alignment looks ahead for the
 * nearest place where both sequences agree again for TF_ALIGN_MATCH keys in a row (nearest =
 * fewest keys skipped on both sides together, at most TF_ALIGN_WINDOW on each); the keys
 * skipped become one-sided columns. When no such place is near, the two keys at the cursors
 * become one-sided columns (first the one of `a`) and both cursors move on.
 *
 * This is a greedy diff, not a longest common subsequence: it costs about the length of the
 * sequences while they agree, which is what two passes through the same code mostly do, and
 * it never looks further than the window, so long stretches that differ stay cheap.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/vec.h"

constexpr size_t TF_ALIGN_WINDOW = 64;
constexpr size_t TF_ALIGN_MATCH = 4;

/* One column: the index of an item of `a` and one of `b`, or -1 for a gap. */
typedef struct {
    int64_t a;
    int64_t b;
} TfAlignColumn;

/* The columns of `a` (`a_count` keys) and `b` lined up, in order, into `columns`
   (TfAlignColumn, from `arena`). Every item of both appears exactly once, in its order. */
void tf_align(Arena *arena, const uint64_t *a, size_t a_count, const uint64_t *b,
              size_t b_count, Vec *columns);
