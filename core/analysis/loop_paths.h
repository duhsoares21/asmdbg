/*
 * analysis/loop_paths.h — the values a variable can have when execution reaches a loop, and
 * the path that brings each one.
 *
 * The walk starts at the program's entry point and follows every jump and call with an
 * explicit state: the value of the variable under study, of the control variables (flags
 * such as `state` or `started`, which decide what runs and rule out impossible paths) and of
 * the registers that carry them, the last comparison, and which instruction last wrote the
 * variable. A comparison of known values decides its jump; anything unknown goes both ways.
 * A function called twice with the same state is walked once, and its results go back only
 * to the calls made with that state, so no path enters by one call and leaves by another.
 *
 * Values are intervals. An instruction that keeps producing new ones (inc in a loop) is
 * widened after a few: "1, 2, 3" becomes "1 or more", which makes the walk end.
 */
#pragma once

#include <stdint.h>

#include "analysis/loop_graph.h"
#include "base/arena.h"
#include "base/vec.h"

/* An interval of integers, open on the sides without a limit; not `is_known`: any value. */
typedef struct {
    int64_t low;
    int64_t high;
    bool is_known;
    bool has_low;
    bool has_high;
    uint8_t bits;               /* the part of the register or memory it describes */
    uint32_t always_zero;       /* values are compared byte by byte: no padding */
} LoopValue;

static_assert(sizeof(LoopValue) == 24, "LoopValue has no padding");

/* The variable reaching the head of a loop from outside the loop. */
typedef struct {
    uint32_t loop;              /* the position of the loop in the list given to the walk */
    uint32_t step;              /* where the path ends, for loop_paths_calls */
    LoopValue value;
    uint32_t writer;            /* the node that wrote the value, or LOOP_NONE: initial */
    bool is_from_entry;         /* the function was entered with that same value */
} LoopArrival;

/* A loop: the nodes from its head to a jump back to it. Two loops can share a head (an inner
   loop that is the first thing in the outer one). */
typedef struct {
    uint32_t head;
    uint32_t end;
} LoopRegion;

typedef struct LoopPaths LoopPaths;

/* Walks the program for `variable`: `control` (uint32_t) are the control variables and `loops`
   (LoopRegion) the loops whose arrivals are wanted. nullptr when the walk passes its limit
   of steps: nothing can be said then. Lives in `arena`. */
const LoopPaths *loop_paths_walk(Arena *arena, const LoopGraph *graph, uint32_t variable,
                                 const Vec *control, const Vec *loops);

/* Every arrival (LoopArrival), the ones with the shortest paths first. */
const Vec *loop_paths_arrivals(const LoopPaths *paths);

/* The call instructions in progress at a step, from the entry point down. */
Vec loop_paths_calls(Arena *arena, const LoopPaths *paths, uint32_t step);      /* uint32_t */

/* Whether no integer is in both. */
bool loop_value_is_disjoint(LoopValue a, LoopValue b);
bool loop_value_is_constant(LoopValue value);
