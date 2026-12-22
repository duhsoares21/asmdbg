/*
 * server/timeflow_browse.c — the TimeFlow questions that move through a recording: where a
 * tick is (its instruction, function and the runs around it), the loops the program ran
 * (to choose the frame marker) and every change of a value. See timeflow.h.
 *
 * They go through the index of the recording (timeflow/index.h), so they cost about the
 * same at any tick of a long recording; the index is built on the first question after the
 * recording changed and kept in the server.
 */
#include "server/timeflow.h"

#include <stdlib.h>
#include <string.h>

#include "base/map.h"
#include "dos/flow.h"
#include "server/protocol.h"
#include "timeflow/replay.h"

constexpr int64_t MAX_AROUND = 500;
constexpr int64_t DEFAULT_LOOPS = 50;

/* ------------------------------------------------------------------ where a tick is */

/* The nearest symbol at or before `address`: any label (`label`) and one that is not local,
   without a '.' (`function`). Empty when there is none. */
static void symbols_before(const TfInfo *info, uint64_t address, Str *function, Str *label) {
    const TfSymbol *best_function = nullptr;
    const TfSymbol *best_label = nullptr;
    for (size_t i = 0; i < info->symbols.count; i++) {
        const TfSymbol *symbol = vec_at(&info->symbols, i);
        if (symbol->address > address) {
            continue;
        }
        if (best_label == nullptr || symbol->address >= best_label->address) {
            best_label = symbol;
        }
        bool is_local = memchr(symbol->name.data, '.', symbol->name.length) != nullptr;
        if (!is_local && (best_function == nullptr || symbol->address >= best_function->address)) {
            best_function = symbol;
        }
    }
    *function = best_function != nullptr ? best_function->name : (Str){ 0 };
    *label = best_label != nullptr ? best_label->name : (Str){ 0 };
}

static void set_symbols(const TimeflowView *view, Value *object, Arena *arena,
                        uint64_t address) {
    Str function;
    Str label;
    symbols_before(view->info, address, &function, &label);
    protocol_set_string(object, arena, "function", function);
    protocol_set_string(object, arena, "label", label);
}

/* The instruction of `tick` inside its run (the run's start when it cannot be decoded). */
static uint64_t address_in_run(const TimeflowView *view, Arena *arena, const TfRun *run,
                               uint64_t tick) {
    Vec addresses;
    dos_flow_run_addresses(view->recording, run, arena, &addresses);
    uint64_t index = tick - run->tick;
    return index < addresses.count ? *(uint32_t *)vec_at(&addresses, (size_t)index) : run->start;
}

bool timeflow_at(Server *server, Arena *arena, const Value *args, Value **result,
                 Error *error) {
    TimeflowView view;
    uint64_t tick;
    bool has_around;
    int64_t around = 0;
    if (!timeflow_view_decoded(server, &view, error)
        || !timeflow_covered_tick(view.recording, args, &tick, error)
        || !protocol_optional_integer(args, "around", &has_around, &around, error)) {
        return false;
    }
    if (around < 0 || around > MAX_AROUND) {
        error_set(error, "'around' invalido: de 0 a %lld", (long long)MAX_AROUND);
        return false;
    }
    const TfIndex *index = timeflow_index(server, &view);
    bool is_end = tick == view.recording->now_tick;
    /* At the end no instruction runs: the runs before it are the last ones. */
    uint64_t asked = is_end && tick > view.recording->base_tick ? tick - 1 : tick;
    Vec runs;
    size_t current = 0;
    uint64_t ordinal = 0;
    bool has_run = tf_index_runs_near(index, arena, asked, (size_t)around,
                                      is_end ? 0 : (size_t)around, &runs, &current, &ordinal);

    *result = value_new_object(arena);
    protocol_set_unsigned(*result, arena, "tick", tick);
    protocol_set_bool(*result, arena, "end", is_end);
    if (has_run && !is_end) {
        uint64_t address = address_in_run(&view, arena, vec_at(&runs, current), tick);
        protocol_set_unsigned(*result, arena, "addr", address);
        timeflow_set_place(&view, *result, arena, address);
        set_symbols(&view, *result, arena, address);
    } else {
        protocol_set_null(*result, arena, "addr");
        timeflow_set_place(&view, *result, arena, UINT64_MAX);
    }
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < runs.count; i++) {
        const TfRun *run = vec_at(&runs, i);
        Value *item = timeflow_run_value(&view, arena, run);
        set_symbols(&view, item, arena, run->start);
        value_array_push(list, item);
    }
    protocol_set(*result, "runs", list);
    if (has_run && !is_end) {
        protocol_set_unsigned(*result, arena, "current", current);
        protocol_set_unsigned(*result, arena, "run_index", ordinal);
    } else {
        protocol_set_null(*result, arena, "current");
        protocol_set_null(*result, arena, "run_index");
    }
    return true;
}

/* ------------------------------------------------------------------ loops */

typedef struct {
    uint64_t head;
    uint64_t back_jumps;
    uint64_t span;          /* bytes from the head to the farthest jump back to it */
} Loop;

static int compare_loops(const void *left, const void *right) {
    const Loop *a = *(Loop *const *)left;
    const Loop *b = *(Loop *const *)right;
    if (a->span != b->span) {
        return a->span < b->span ? 1 : -1;
    }
    if (a->back_jumps != b->back_jumps) {
        return a->back_jumps < b->back_jumps ? 1 : -1;
    }
    return a->head < b->head ? -1 : a->head > b->head;
}

/* Loops = jumps back: a run that ends in a jump (not a call or return) followed by a run
   that starts at or before it. Sorted by span, largest first: the outermost loop that ran
   more than once (two jumps back) is the suggested frame marker, as the main loop of a
   program usually is. */
bool timeflow_loops(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error) {
    TimeflowView view;
    bool has_limit;
    int64_t limit = DEFAULT_LOOPS;
    if (!timeflow_view_decoded(server, &view, error)
        || !protocol_optional_integer(args, "limit", &has_limit, &limit, error)) {
        return false;
    }
    Vec runs;
    (void)tf_replay_runs(view.recording, arena, 0, UINT64_MAX, 0, &runs);
    Map loops;
    map_init(&loops, arena);
    Map jumps;                  /* "segment:last" -> bool *, decoded once per place */
    map_init(&jumps, arena);
    for (size_t i = 1; i < runs.count; i++) {
        const TfRun *before = vec_at(&runs, i - 1);
        const TfRun *run = vec_at(&runs, i);
        if (run->tick != before->tick + before->count || run->segment != before->segment
            || run->start > before->last) {
            continue;
        }
        Str place = str_format(arena, "%u:%llu", before->segment,
                               (unsigned long long)before->last);
        bool *is_jump = map_get(&jumps, place);
        if (is_jump == nullptr) {
            is_jump = arena_alloc(arena, sizeof *is_jump);
            *is_jump = dos_flow_run_ends_in_jump(view.recording, before);
            map_put(&jumps, place, is_jump);
        }
        if (!*is_jump) {
            continue;
        }
        Str key = str_format(arena, "%llu", (unsigned long long)run->start);
        Loop *loop = map_get(&loops, key);
        if (loop == nullptr) {
            loop = arena_alloc(arena, sizeof *loop);
            *loop = (Loop){ .head = run->start };
            map_put(&loops, key, loop);
        }
        loop->back_jumps += 1;
        if (before->last - run->start > loop->span) {
            loop->span = before->last - run->start;
        }
    }
    size_t count = loops.entries.count;
    Loop **sorted = arena_alloc(arena, sizeof *sorted * (count > 0 ? count : 1));
    for (size_t i = 0; i < count; i++) {
        sorted[i] = ((const MapEntry *)vec_at(&loops.entries, i))->value;
    }
    qsort(sorted, count, sizeof *sorted, compare_loops);

    Value *list = value_new_array(arena);
    const Loop *suggested = nullptr;
    for (size_t i = 0; i < count; i++) {
        if (suggested == nullptr && sorted[i]->back_jumps >= 2) {
            suggested = sorted[i];
        }
        if (limit > 0 && (int64_t)i >= limit) {
            continue;
        }
        Value *item = value_new_object(arena);
        protocol_set_unsigned(item, arena, "addr", sorted[i]->head);
        protocol_set_unsigned(item, arena, "back_jumps", sorted[i]->back_jumps);
        protocol_set_unsigned(item, arena, "span", sorted[i]->span);
        timeflow_set_place(&view, item, arena, sorted[i]->head);
        set_symbols(&view, item, arena, sorted[i]->head);
        value_array_push(list, item);
    }
    *result = value_new_object(arena);
    protocol_set(*result, "loops", list);
    if (suggested != nullptr) {
        protocol_set_unsigned(*result, arena, "suggested", suggested->head);
    } else {
        protocol_set_null(*result, arena, "suggested");
    }
    return true;
}

/* ------------------------------------------------------------------ changes */

bool timeflow_changes(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error) {
    TimeflowView view;
    uint64_t address;
    size_t size;
    uint64_t from;
    uint64_t to;
    size_t limit;
    if (!timeflow_view(server, &view, error)
        || !timeflow_memory_range(&view, args, &address, &size, error)
        || !timeflow_range_of(view.recording, args, &from, &to, error)
        || !timeflow_limit_of(args, &limit, error)) {
        return false;
    }
    Vec changes;
    bool is_truncated = tf_index_changes(timeflow_index(server, &view), arena, address, size,
                                         from, to, limit, &changes);
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < changes.count; i++) {
        const TfChange *change = vec_at(&changes, i);
        Value *item = value_new_object(arena);
        protocol_set_unsigned(item, arena, "tick", change->tick);
        protocol_set_unsigned(item, arena, "at", change->at);
        protocol_set_string(item, arena, "origin",
                            str_from_cstr(timeflow_origin_name(change->origin)));
        protocol_set_string(item, arena, "hex",
                            protocol_hex(arena, (Str){ (const char *)change->bytes, size }));
        timeflow_set_place(&view, item, arena, change->at);
        value_array_push(list, item);
    }
    *result = value_new_object(arena);
    protocol_set_unsigned(*result, arena, "addr", address);
    protocol_set_unsigned(*result, arena, "size", size);
    protocol_set(*result, "changes", list);
    protocol_set_bool(*result, arena, "truncated", is_truncated);
    return true;
}
