/*
 * server/timeflow_compare.c — the TimeFlow questions that compare two stretches of a
 * recording (FX2): the passes through a function that split it into stretches, the user's
 * marks, and A x B (timeflow/compare.h) lined up block by block, with what only one of them
 * executed and the divergences that can do harm. See timeflow.h.
 *
 * flow_compare keeps its result in the server (Server.flow_compare) so the window can move
 * through it with flow_compare_at; it is dropped when the recording changes.
 */
#include "server/timeflow.h"

#include <stdlib.h>
#include <string.h>

#include "server/protocol.h"
#include "timeflow/compare.h"
#include "timeflow/replay.h"

constexpr int64_t DEFAULT_CANDIDATES = 50;
constexpr int64_t MAX_AROUND = 500;
constexpr size_t MAX_ONLY_SHOWN = 200;
constexpr size_t MAX_HIDDEN_SHOWN = 200;
constexpr size_t MAX_ONLY_WRITES = 20;

static void set_function(const TimeflowView *view, Value *object, Arena *arena,
                         uint64_t address) {
    const TfSymbol *function;
    uint64_t end;
    if (tf_info_function_at(view->info, address, &function, &end)) {
        protocol_set_string(object, arena, "function", function->name);
    } else {
        protocol_set_string(object, arena, "function", STR_LIT(""));
    }
}

/* ------------------------------------------------------------------ stretches */

typedef struct {
    const TfSymbol *symbol;
    uint64_t entries;
    uint64_t first;
} Entry;

static int compare_by_address(const void *left, const void *right) {
    const Entry *a = left;
    const Entry *b = right;
    return a->symbol->address < b->symbol->address ? -1
           : a->symbol->address > b->symbol->address;
}

/* Fewest entries first (a function entered twice marks two rounds of a program better than
   one entered every frame), then the one entered first. */
static int compare_candidates(const void *left, const void *right) {
    const Entry *a = *(const Entry *const *)left;
    const Entry *b = *(const Entry *const *)right;
    if (a->entries != b->entries) {
        return a->entries < b->entries ? -1 : 1;
    }
    return a->first < b->first ? -1 : a->first > b->first;
}

static Entry *entry_for(Entry *entries, size_t count, uint64_t address) {
    size_t low = 0;
    size_t high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (entries[middle].symbol->address < address) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low < count && entries[low].symbol->address == address ? &entries[low] : nullptr;
}

/* The functions entered more than once, as candidates to split the recording, best first
   (into `*ranked`); returns how many. */
static size_t rank_candidates(const TimeflowView *view, Arena *arena, const Vec *runs,
                              Entry ***ranked) {
    const TfInfo *info = view->info;
    Entry *entries = arena_alloc(arena, sizeof *entries * (info->symbols.count + 1));
    size_t count = 0;
    for (size_t i = 0; i < info->symbols.count; i++) {
        const TfSymbol *symbol = vec_at(&info->symbols, i);
        if (memchr(symbol->name.data, '.', symbol->name.length) == nullptr
            && tf_info_line_at(info, symbol->address) != nullptr) {
            entries[count++] = (Entry){ .symbol = symbol };
        }
    }
    qsort(entries, count, sizeof *entries, compare_by_address);
    for (size_t r = 0; r < runs->count; r++) {
        const TfRun *run = vec_at(runs, r);
        Entry *entry = entry_for(entries, count, run->start);
        if (entry != nullptr) {
            entry->first = entry->entries == 0 ? run->tick : entry->first;
            entry->entries += 1;
        }
    }
    Entry **chosen = arena_alloc(arena, sizeof *chosen * (count + 1));
    size_t chosen_count = 0;
    for (size_t i = 0; i < count; i++) {
        if (entries[i].entries >= 2) {
            chosen[chosen_count++] = &entries[i];
        }
    }
    qsort(chosen, chosen_count, sizeof *chosen, compare_candidates);
    *ranked = chosen;
    return chosen_count;
}

static void candidates(const TimeflowView *view, Arena *arena, const Vec *runs, int64_t limit,
                       Value **result) {
    Entry **chosen;
    size_t chosen_count = rank_candidates(view, arena, runs, &chosen);
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < chosen_count && (limit <= 0 || (int64_t)i < limit); i++) {
        Value *item = value_new_object(arena);
        protocol_set_string(item, arena, "function", chosen[i]->symbol->name);
        protocol_set_unsigned(item, arena, "addr", chosen[i]->symbol->address);
        protocol_set_unsigned(item, arena, "entries", chosen[i]->entries);
        protocol_set_unsigned(item, arena, "first", chosen[i]->first);
        value_array_push(list, item);
    }
    *result = value_new_object(arena);
    protocol_set(*result, "candidates", list);
    if (chosen_count > 0) {
        protocol_set_unsigned(*result, arena, "suggested", chosen[0]->symbol->address);
    } else {
        protocol_set_null(*result, arena, "suggested");
    }
}

/* Stretches = each entry into a function (a run starting at its address) up to the next one
   or the end of the recording; without a function, the candidates for it. */
bool timeflow_segments(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error) {
    TimeflowView view;
    bool has_limit;
    int64_t limit = DEFAULT_CANDIDATES;
    if (!timeflow_view(server, &view, error)
        || !protocol_optional_integer(args, "limit", &has_limit, &limit, error)) {
        return false;
    }
    Vec runs;
    (void)tf_replay_runs(view.recording, arena, 0, UINT64_MAX, 0, &runs);
    bool has_place = protocol_optional_string(args, "symbol", (Str){ 0 }).length > 0
                     || protocol_value(args, "addr") != nullptr;
    if (!has_place) {
        candidates(&view, arena, &runs, limit, result);
        return true;
    }
    uint64_t address;
    if (!timeflow_code_address(&view, args, &address, error)) {
        return false;
    }
    Value *list = value_new_array(arena);
    Value *open = nullptr;
    for (size_t r = 0; r < runs.count; r++) {
        const TfRun *run = vec_at(&runs, r);
        if (run->start != address) {
            continue;
        }
        if (open != nullptr) {
            protocol_set_unsigned(open, arena, "to", run->tick);
        }
        open = value_new_object(arena);
        protocol_set_unsigned(open, arena, "from", run->tick);
        value_array_push(list, open);
    }
    if (open != nullptr) {
        protocol_set_unsigned(open, arena, "to", view.recording->now_tick);
    }
    *result = value_new_object(arena);
    protocol_set_unsigned(*result, arena, "addr", address);
    set_function(&view, *result, arena, address);
    timeflow_set_place(&view, *result, arena, address);
    protocol_set(*result, "segments", list);
    return true;
}

/* ------------------------------------------------------------------ alignment (FX4b1) */

constexpr size_t MAX_ALIGN_CHECKED = 6;     /* comparisons tried at most */
constexpr uint64_t SAME_MOMENT = 2000;      /* entries this close are one moment (a function
                                               and what it calls right away) */
constexpr uint64_t ALIGN_PROBE_TICKS = 300000;  /* of each stretch compared */

/* The first three entries into `address` (the third: the end of the recording when there
   are only two). */
static void entries_of(const Vec *runs, uint64_t address, uint64_t now, uint64_t ticks[3]) {
    size_t found = 0;
    ticks[2] = now;
    for (size_t r = 0; r < runs->count && found < 3; r++) {
        const TfRun *run = vec_at(runs, r);
        if (run->start == address) {
            ticks[found++] = run->tick;
        }
    }
}

static uint64_t distance(uint64_t a, uint64_t b) {
    return a > b ? a - b : b - a;
}

/* Whether A x B over the beginning of the first two entries shows a divergence that sent a
   write elsewhere: the mark of a real problem (a value inherited from the other pass used as
   an index or a pointer), unlike timers and frame counters that differ between any two
   passes. */
static bool shows_moved_write(const TimeflowView *view, const TfMachine *machine,
                              const uint64_t ticks[3]) {
    TfSpan a = { ticks[0], ticks[1] };
    TfSpan b = { ticks[1], ticks[2] };
    a.to = a.to - a.from > ALIGN_PROBE_TICKS ? a.from + ALIGN_PROBE_TICKS : a.to;
    b.to = b.to - b.from > ALIGN_PROBE_TICKS ? b.from + ALIGN_PROBE_TICKS : b.to;
    if (b.to <= b.from) {
        return false;
    }
    TfCompare compare;
    memset(&compare, 0, sizeof compare);
    tf_compare_build(&compare, view->recording, view->info, machine, a, b);
    bool is_moved = false;
    for (size_t d = 0; d < compare.divergences.count && !is_moved; d++) {
        const TfDivergence *divergence = vec_at(&compare.divergences, d);
        is_moved = divergence->moved.is_found;
    }
    tf_compare_free(&compare);
    return is_moved;
}

bool timeflow_suggest_align(Server *server, Arena *arena, const Value *args, Value **result,
                            Error *error) {
    TimeflowView view;
    bool has_limit;
    int64_t limit = (int64_t)MAX_ALIGN_CHECKED;
    if (!timeflow_view(server, &view, error)
        || !protocol_optional_integer(args, "limit", &has_limit, &limit, error)) {
        return false;
    }
    if (view.is_recording) {
        error_set(error, "pare a gravacao antes de comparar (flow_stop)");
        return false;
    }
    limit = limit < 1 ? 1 : limit;
    Vec runs;
    (void)tf_replay_runs(view.recording, arena, 0, UINT64_MAX, 0, &runs);
    Entry **chosen;
    size_t count = rank_candidates(&view, arena, &runs, &chosen);
    *result = value_new_object(arena);
    if (count == 0) {
        protocol_set_null(*result, arena, "addr");
        return true;
    }
    TfMachine machine = timeflow_machine(&view);
    uint64_t (*checked)[3] = arena_alloc(arena, sizeof *checked * (size_t)(limit + 1));
    int64_t checked_count = 0;
    Value *list = value_new_array(arena);
    const Entry *best = nullptr;
    for (size_t i = 0; i < count && checked_count < limit && best == nullptr; i++) {
        uint64_t ticks[3];
        entries_of(&runs, chosen[i]->symbol->address, view.recording->now_tick, ticks);
        bool is_same = false;
        for (int64_t c = 0; c < checked_count && !is_same; c++) {
            is_same = distance(ticks[0], checked[c][0]) < SAME_MOMENT
                      && distance(ticks[1], checked[c][1]) < SAME_MOMENT;
        }
        if (is_same) {
            continue;
        }
        memcpy(checked[checked_count++], ticks, sizeof ticks);
        bool is_moved = shows_moved_write(&view, &machine, ticks);
        Value *item = value_new_object(arena);
        protocol_set_string(item, arena, "function", chosen[i]->symbol->name);
        protocol_set_unsigned(item, arena, "addr", chosen[i]->symbol->address);
        protocol_set_bool(item, arena, "moved", is_moved);
        value_array_push(list, item);
        best = is_moved ? chosen[i] : nullptr;
    }
    const char *reason = best != nullptr ? "moved" : "entries";
    best = best != nullptr ? best : chosen[0];
    protocol_set_unsigned(*result, arena, "addr", best->symbol->address);
    protocol_set_string(*result, arena, "function", best->symbol->name);
    protocol_set_string(*result, arena, "reason", str_from_cstr(reason));
    protocol_set(*result, "checked", list);
    return true;
}

/* ------------------------------------------------------------------ A x B */

static bool span_of(const TfRecording *recording, const Value *args, const char *name,
                    TfSpan *span, Error *error) {
    const Value *object = protocol_value(args, name);
    if (object == nullptr || object->kind != VALUE_OBJECT) {
        error_set(error, "'%s' deve ser {from, to}", name);
        return false;
    }
    int64_t from;
    int64_t to;
    if (!protocol_integer(object, "from", &from, error)
        || !protocol_integer(object, "to", &to, error)) {
        return false;
    }
    if (from < 0 || to <= from || !tf_replay_covers(recording, (uint64_t)from)
        || !tf_replay_covers(recording, (uint64_t)to)) {
        error_set(error, "trecho %s invalido: de %lld a %lld (gravacao de %llu a %llu)", name,
                  (long long)from, (long long)to, (unsigned long long)recording->base_tick,
                  (unsigned long long)recording->now_tick);
        return false;
    }
    *span = (TfSpan){ (uint64_t)from, (uint64_t)to };
    return true;
}

static const char *side_name(int side) {
    return side == TF_SIDE_A ? "a" : "b";
}

static Value *uses_value(Arena *arena, uint8_t uses) {
    Value *list = value_new_array(arena);
    static const struct {
        uint8_t flag;
        const char *name;
    } NAMES[] = {
        { TF_FACT_INDEX, "index" },
        { TF_FACT_POINTER, "pointer" },
        { TF_FACT_CONDITION, "condition" },
        { TF_FACT_LOOP, "loop" },
    };
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        if ((uses & NAMES[i].flag) != 0) {
            value_array_push(list, value_new_string(arena, str_from_cstr(NAMES[i].name)));
        }
    }
    return list;
}

/* The symbol whose bytes include `address` (the nearest one before it that reaches it). */
static const TfSymbol *symbol_holding(const TfInfo *info, uint64_t address) {
    const TfSymbol *best = nullptr;
    for (size_t i = 0; i < info->symbols.count; i++) {
        const TfSymbol *symbol = vec_at(&info->symbols, i);
        uint64_t size = symbol->size > 0 ? symbol->size : 1;
        if (symbol->address <= address && address < symbol->address + size
            && (best == nullptr || symbol->address > best->address)) {
            best = symbol;
        }
    }
    return best;
}

static Str hex_of(Arena *arena, const TfIndex *index, uint64_t tick, uint64_t address,
                  size_t size) {
    uint8_t *bytes = arena_alloc(arena, size);
    if (!tf_index_memory(index, tick, address, size, bytes)) {
        return STR_LIT("");
    }
    return protocol_hex(arena, (Str){ (const char *)bytes, size });
}

/* The variables the program wrote inside a stretch only one side ran, with their value when
   it ended. */
static Value *only_writes(const TimeflowView *view, Arena *arena, const TfIndex *index,
                          const TfOnly *only) {
    Vec writes;
    (void)tf_replay_writes(view->recording, arena, only->from, only->to, 0, &writes);
    Value *list = value_new_array(arena);
    const TfSymbol **seen = arena_alloc(arena, sizeof *seen * (MAX_ONLY_WRITES + 1));
    size_t seen_count = 0;
    for (size_t w = 0; w < writes.count && seen_count < MAX_ONLY_WRITES; w++) {
        const TfWrite *write = vec_at(&writes, w);
        const TfSymbol *symbol = write->origin == TF_ORIGIN_PROGRAM
                                     ? symbol_holding(view->info, write->address) : nullptr;
        bool is_new = symbol != nullptr;
        for (size_t s = 0; s < seen_count && is_new; s++) {
            is_new = seen[s] != symbol;
        }
        if (!is_new) {
            continue;
        }
        seen[seen_count++] = symbol;
        size_t size = symbol->size < 1 ? 1 : symbol->size > 64 ? 64 : (size_t)symbol->size;
        Value *item = value_new_object(arena);
        protocol_set_string(item, arena, "symbol", symbol->name);
        protocol_set_unsigned(item, arena, "addr", symbol->address);
        protocol_set_string(item, arena, "hex",
                            hex_of(arena, index, only->to, symbol->address, size));
        value_array_push(list, item);
    }
    return list;
}

static Value *only_value(const TimeflowView *view, Arena *arena, const TfIndex *index,
                         const TfOnly *only, bool with_writes) {
    Value *item = value_new_object(arena);
    protocol_set_string(item, arena, "side", str_from_cstr(side_name(only->side)));
    protocol_set_unsigned(item, arena, "from", only->from);
    protocol_set_unsigned(item, arena, "to", only->to);
    protocol_set_unsigned(item, arena, "column", only->first_column);
    protocol_set_unsigned(item, arena, "columns", only->column_count);
    protocol_set_unsigned(item, arena, "start", only->start);
    protocol_set_unsigned(item, arena, "last", only->last);
    timeflow_set_place(view, item, arena, only->start);
    const TfLine *last_line = tf_info_line_at(view->info, only->last);
    if (last_line != nullptr) {
        protocol_set_integer(item, arena, "last_line", last_line->line);
    } else {
        protocol_set_null(item, arena, "last_line");
    }
    set_function(view, item, arena, only->start);
    if (with_writes) {
        protocol_set(item, "writes", only_writes(view, arena, index, only));
    }
    return item;
}

static Value *side_value(const TimeflowView *view, Arena *arena, const TfIndex *index,
                         const TfDivergence *divergence, int side) {
    Value *item = value_new_object(arena);
    protocol_set_unsigned(item, arena, "tick", divergence->tick[side]);
    protocol_set_string(item, arena, "hex",
                        protocol_hex(arena, (Str){ (const char *)divergence->value[side],
                                                   divergence->size }));
    protocol_set_bool(item, arena, "written", divergence->written[side]);
    TfWrite write;
    if (tf_index_last_write(index, divergence->tick[side], divergence->symbol->address,
                            divergence->size, &write)) {
        protocol_set(item, "last_write", timeflow_write_value(view, arena, &write));
    } else {
        protocol_set_null(item, arena, "last_write");
    }
    return item;
}

/* A write the divergent variable sent to different places in A and B (TfMovedWrite). */
static Value *moved_value(const TimeflowView *view, Arena *arena, const TfMovedWrite *moved) {
    if (!moved->is_found) {
        return value_new_null(arena);
    }
    Value *item = value_new_object(arena);
    protocol_set_unsigned(item, arena, "at", moved->at);
    protocol_set_unsigned(item, arena, "column", moved->column);
    timeflow_set_place(view, item, arena, moved->at);
    set_function(view, item, arena, moved->at);
    for (int side = 0; side < 2; side++) {
        const TfWrite *write = &moved->write[side];
        Value *written = timeflow_write_value(view, arena, write);
        const TfSymbol *symbol = symbol_holding(view->info, write->address);
        if (symbol != nullptr) {
            protocol_set_string(written, arena, "symbol", symbol->name);
            protocol_set_unsigned(written, arena, "offset", write->address - symbol->address);
        } else {
            protocol_set_null(written, arena, "symbol");
        }
        protocol_set(item, side_name(side), written);
    }
    return item;
}

static Value *divergence_value(const TimeflowView *view, Arena *arena, const TfIndex *index,
                               const TfDivergence *divergence, bool is_full) {
    Value *item = value_new_object(arena);
    protocol_set_string(item, arena, "symbol", divergence->symbol->name);
    protocol_set_unsigned(item, arena, "addr", divergence->symbol->address);
    protocol_set_unsigned(item, arena, "size", divergence->size);
    protocol_set_unsigned(item, arena, "at", divergence->at);
    protocol_set_unsigned(item, arena, "column", divergence->column);
    timeflow_set_place(view, item, arena, divergence->at);
    set_function(view, item, arena, divergence->at);
    protocol_set(item, "uses", uses_value(arena, divergence->uses));
    if (is_full) {
        protocol_set(item, "a", side_value(view, arena, index, divergence, TF_SIDE_A));
        protocol_set(item, "b", side_value(view, arena, index, divergence, TF_SIDE_B));
        protocol_set(item, "moved", moved_value(view, arena, &divergence->moved));
    } else {
        for (int side = 0; side < 2; side++) {
            Value *brief = value_new_object(arena);
            protocol_set_unsigned(brief, arena, "tick", divergence->tick[side]);
            protocol_set_string(brief, arena, "hex",
                                protocol_hex(arena, (Str){ (const char *)divergence->value[side],
                                                           divergence->size }));
            protocol_set(item, side_name(side), brief);
        }
    }
    return item;
}

bool timeflow_compare(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error) {
    TimeflowView view;
    TfSpan spans[2];
    bool has_max_runs;
    int64_t max_runs = (int64_t)TF_COMPARE_MAX_RUNS;
    if (!timeflow_view(server, &view, error)
        || !span_of(view.recording, args, "a", &spans[TF_SIDE_A], error)
        || !span_of(view.recording, args, "b", &spans[TF_SIDE_B], error)
        || !protocol_optional_integer(args, "max_runs", &has_max_runs, &max_runs, error)) {
        return false;
    }
    if (max_runs < 1 || max_runs > (int64_t)TF_COMPARE_MAX_RUNS) {
        error_set(error, "'max_runs' invalido: de 1 a %zu", TF_COMPARE_MAX_RUNS);
        return false;
    }
    if (view.is_recording) {
        error_set(error, "pare a gravacao antes de comparar (flow_stop)");
        return false;
    }
    TfMachine machine = timeflow_machine(&view);
    TfCompare *compare = &server->flow_compare;
    tf_compare_build_with(compare, view.recording, view.info, &machine, spans[TF_SIDE_A],
                          spans[TF_SIDE_B], (size_t)max_runs);
    const TfIndex *index = timeflow_index(server, &view);

    *result = value_new_object(arena);
    Value *steps = value_new_object(arena);
    protocol_set_unsigned(steps, arena, "a", compare->side[TF_SIDE_A].steps.count);
    protocol_set_unsigned(steps, arena, "b", compare->side[TF_SIDE_B].steps.count);
    protocol_set(*result, "steps", steps);
    protocol_set_unsigned(*result, arena, "columns", compare->columns.count);
    protocol_set_bool(*result, arena, "truncated", compare->side[TF_SIDE_A].is_truncated
                                                       || compare->side[TF_SIDE_B].is_truncated);
    /* how far each stretch was lined up: past it (a cut stretch) the window shows plain flow */
    Value *aligned = value_new_object(arena);
    for (int s = 0; s < 2; s++) {
        Value *span = value_new_object(arena);
        protocol_set_unsigned(span, arena, "from", compare->side[s].span.from);
        protocol_set_unsigned(span, arena, "to", compare->side[s].aligned_to);
        protocol_set(aligned, side_name(s), span);
    }
    protocol_set(*result, "aligned", aligned);
    /* the stretches the divergences lead to come with their writes */
    bool *is_linked = arena_alloc(arena, compare->only.count + 1);
    memset(is_linked, 0, compare->only.count + 1);
    for (size_t d = 0; d < compare->divergences.count; d++) {
        const TfDivergence *divergence = vec_at(&compare->divergences, d);
        if (divergence->only >= 0) {
            is_linked[divergence->only] = true;
        }
    }
    Value *only = value_new_array(arena);
    for (size_t o = 0; o < compare->only.count && o < MAX_ONLY_SHOWN; o++) {
        value_array_push(only, only_value(&view, arena, index, vec_at(&compare->only, o),
                                          is_linked[o]));
    }
    protocol_set(*result, "only", only);
    protocol_set_unsigned(*result, arena, "only_count", compare->only.count);
    Value *divergences = value_new_array(arena);
    for (size_t d = 0; d < compare->divergences.count; d++) {
        const TfDivergence *divergence = vec_at(&compare->divergences, d);
        Value *item = divergence_value(&view, arena, index, divergence, true);
        if (divergence->only >= 0 && (size_t)divergence->only < MAX_ONLY_SHOWN) {
            protocol_set_unsigned(item, arena, "only", (uint64_t)divergence->only);
        } else {
            protocol_set_null(item, arena, "only");
        }
        value_array_push(divergences, item);
    }
    protocol_set(*result, "divergences", divergences);
    Value *hidden = value_new_array(arena);
    for (size_t h = 0; h < compare->hidden.count && h < MAX_HIDDEN_SHOWN; h++) {
        value_array_push(hidden, divergence_value(&view, arena, index,
                                                  vec_at(&compare->hidden, h), false));
    }
    protocol_set(*result, "hidden", hidden);
    protocol_set_unsigned(*result, arena, "hidden_count", compare->hidden.count);
    return true;
}

static Value *step_value(const TimeflowView *view, Arena *arena, const TfStep *step) {
    Value *item = value_new_object(arena);
    protocol_set_unsigned(item, arena, "tick", step->tick);
    protocol_set_unsigned(item, arena, "end", step->end);
    protocol_set_unsigned(item, arena, "start", step->start);
    protocol_set_unsigned(item, arena, "last", step->last);
    timeflow_set_place(view, item, arena, step->start);
    const TfLine *last_line = tf_info_line_at(view->info, step->last);
    if (last_line != nullptr) {
        protocol_set_integer(item, arena, "last_line", last_line->line);
    } else {
        protocol_set_null(item, arena, "last_line");
    }
    set_function(view, item, arena, step->start);
    return item;
}

bool timeflow_compare_at(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error) {
    TimeflowView view;
    Str side_text;
    int64_t tick;
    bool has_around;
    int64_t around = 20;
    if (!timeflow_view(server, &view, error) || !protocol_string(args, "side", &side_text, error)
        || !protocol_integer(args, "tick", &tick, error)
        || !protocol_optional_integer(args, "around", &has_around, &around, error)) {
        return false;
    }
    const TfCompare *compare = &server->flow_compare;
    if (!tf_compare_is_current(compare, view.recording)) {
        error_set(error, "nenhuma comparacao desta gravacao: use flow_compare");
        return false;
    }
    if (!str_equal(side_text, STR_LIT("a")) && !str_equal(side_text, STR_LIT("b"))) {
        error_set(error, "'side' deve ser \"a\" ou \"b\"");
        return false;
    }
    if (around < 0 || around > MAX_AROUND) {
        error_set(error, "'around' invalido: de 0 a %lld", (long long)MAX_AROUND);
        return false;
    }
    int side = str_equal(side_text, STR_LIT("a")) ? TF_SIDE_A : TF_SIDE_B;
    uint64_t asked = tick < 0 ? 0 : (uint64_t)tick;
    *result = value_new_object(arena);
    protocol_set_unsigned(*result, arena, "tick", asked);
    protocol_set_unsigned(*result, arena, "other_tick",
                          tf_compare_other_tick(compare, side, asked));
    size_t step;
    Value *list = value_new_array(arena);
    if (!tf_compare_step_at(compare, side, asked, &step)) {
        protocol_set(*result, "columns", list);
        protocol_set_null(*result, arena, "current");
        protocol_set_null(*result, arena, "column");
        return true;
    }
    size_t column = compare->side[side].column_of[step];
    size_t first = column > (size_t)around ? column - (size_t)around : 0;
    size_t last = column + (size_t)around + 1;
    if (last > compare->columns.count) {
        last = compare->columns.count;
    }
    for (size_t c = first; c < last; c++) {
        const TfAlignColumn *pair = vec_at(&compare->columns, c);
        Value *item = value_new_object(arena);
        for (int s = 0; s < 2; s++) {
            int64_t index = s == TF_SIDE_A ? pair->a : pair->b;
            if (index >= 0) {
                protocol_set(item, side_name(s),
                             step_value(&view, arena,
                                        vec_at(&compare->side[s].steps, (size_t)index)));
            } else {
                protocol_set_null(item, arena, side_name(s));
            }
        }
        value_array_push(list, item);
    }
    protocol_set(*result, "columns", list);
    protocol_set_unsigned(*result, arena, "current", column - first);
    protocol_set_unsigned(*result, arena, "column", column);
    return true;
}

/* ------------------------------------------------------------------ marks */

TfInfo *timeflow_own_info(Server *server) {
    if (server->has_flow_file) {
        return &server->flow_file_info;
    }
    return server->has_flow_x64_recording ? &server->flow_x64_info : &server->flow_info;
}

static Value *marks_value(Arena *arena, const TfInfo *info) {
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < info->marks.count; i++) {
        const TfMark *mark = vec_at(&info->marks, i);
        Value *item = value_new_object(arena);
        protocol_set_unsigned(item, arena, "tick", mark->tick);
        protocol_set_string(item, arena, "label", mark->label);
        value_array_push(list, item);
    }
    return list;
}

bool timeflow_mark(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error) {
    TimeflowView view;
    uint64_t tick;
    if (!timeflow_view(server, &view, error)
        || !timeflow_covered_tick(view.recording, args, &tick, error)) {
        return false;
    }
    TfInfo *info = timeflow_own_info(server);
    tf_info_set_mark(info, tick, protocol_optional_string(args, "label", STR_LIT("")));
    *result = value_new_object(arena);
    protocol_set(*result, "marks", marks_value(arena, info));
    return true;
}

bool timeflow_unmark(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error) {
    TimeflowView view;
    int64_t tick;
    if (!timeflow_view(server, &view, error) || !protocol_integer(args, "tick", &tick, error)) {
        return false;
    }
    TfInfo *info = timeflow_own_info(server);
    bool removed = tick >= 0 && tf_info_remove_mark(info, (uint64_t)tick);
    *result = value_new_object(arena);
    protocol_set(*result, "marks", marks_value(arena, info));
    protocol_set_bool(*result, arena, "removed", removed);
    return true;
}

bool timeflow_marks(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                    Value **result, Error *error) {
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    *result = value_new_object(arena);
    protocol_set(*result, "marks", marks_value(arena, view.info));
    return true;
}
