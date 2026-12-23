/*
 * timeflow/compare.c — two stretches of a recording side by side. See timeflow/compare.h.
 */
#include "timeflow/compare.h"

#include <string.h>

#include <stdlib.h>

#include "base/map.h"

static int compare_addresses(const void *left, const void *right) {
    uint64_t a = *(const uint64_t *)left;
    uint64_t b = *(const uint64_t *)right;
    return a < b ? -1 : a > b;
}

/* ------------------------------------------------------------------ functions */

static bool is_local(Str name) {
    return memchr(name.data, '.', name.length) != nullptr;
}

bool tf_info_function_at(const TfInfo *info, uint64_t address, const TfSymbol **function,
                         uint64_t *end) {
    const TfSymbol *best = nullptr;
    for (size_t i = 0; i < info->symbols.count; i++) {
        const TfSymbol *symbol = vec_at(&info->symbols, i);
        if (symbol->address <= address && !is_local(symbol->name)
            && (best == nullptr || symbol->address >= best->address)) {
            best = symbol;
        }
    }
    if (best == nullptr) {
        return false;
    }
    uint64_t next = UINT64_MAX;
    for (size_t i = 0; i < info->symbols.count; i++) {
        const TfSymbol *symbol = vec_at(&info->symbols, i);
        if (symbol->address > best->address && symbol->address < next
            && !is_local(symbol->name)) {
            next = symbol->address;
        }
    }
    *function = best;
    *end = next;
    return true;
}

/* The first fact at or after `address` (facts are sorted by address). */
static size_t first_fact_from(const TfInfo *info, uint64_t address) {
    size_t low = 0;
    size_t high = info->facts.count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (((const TfFact *)vec_at(&info->facts, middle))->address < address) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low;
}

/* ------------------------------------------------------------------ steps */

/* The sorted addresses where some run of the stretches starts. */
static uint64_t *run_starts(Arena *arena, const TfSide *sides, size_t *count) {
    size_t total = sides[0].runs.count + sides[1].runs.count;
    uint64_t *starts = arena_alloc(arena, sizeof *starts * (total + 1));
    size_t n = 0;
    for (int s = 0; s < 2; s++) {
        for (size_t k = 0; k < sides[s].runs.count; k++) {
            starts[n++] = ((const TfRun *)vec_at(&sides[s].runs, k))->start;
        }
    }
    qsort(starts, n, sizeof *starts, compare_addresses);
    size_t unique = 0;
    for (size_t i = 0; i < n; i++) {
        if (unique == 0 || starts[unique - 1] != starts[i]) {
            starts[unique++] = starts[i];
        }
    }
    *count = unique;
    return starts;
}

static bool contains(const uint64_t *sorted, size_t count, uint64_t address) {
    size_t low = 0;
    size_t high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (sorted[middle] < address) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low < count && sorted[low] == address;
}

/* A block of a run shape: instructions [first, first + count) of the run. */
typedef struct {
    uint32_t first;
    uint32_t count;
    uint64_t start;
    uint64_t last;
} Piece;

/* The blocks of a run (Piece), decoded once per run shape. */
static const Vec *pieces_of(Map *shapes, Arena *arena, const TfMachine *machine,
                            const TfRun *run, const uint64_t *starts, size_t start_count) {
    Str key = str_format(arena, "%u:%llu:%llu:%u", run->segment,
                         (unsigned long long)run->start, (unsigned long long)run->last,
                         run->count);
    Vec *pieces = map_get(shapes, key);
    if (pieces != nullptr) {
        return pieces;
    }
    pieces = arena_alloc(arena, sizeof *pieces);
    vec_init(pieces, arena, sizeof(Piece));
    Vec instructions;
    machine->decode(machine->context, run, arena, &instructions);
    for (size_t i = 0; i < instructions.count; i++) {
        const TfInstruction *instruction = vec_at(&instructions, i);
        bool is_new = i == 0 || ((const TfInstruction *)vec_at(&instructions, i - 1))->ends_block
                      || contains(starts, start_count, instruction->address);
        if (is_new) {
            Piece *piece = vec_push(pieces);
            *piece = (Piece){ .first = (uint32_t)i, .start = instruction->address };
        }
        Piece *piece = vec_at(pieces, pieces->count - 1);
        piece->count += 1;
        piece->last = instruction->address;
    }
    map_put(shapes, key, pieces);
    return pieces;
}

static void build_steps(TfCompare *compare, int which, const TfInfo *info,
                        const TfMachine *machine, Map *shapes, const uint64_t *starts,
                        size_t start_count) {
    TfSide *side = &compare->side[which];
    vec_init(&side->steps, &compare->arena, sizeof(TfStep));
    for (size_t k = 0; k < side->runs.count; k++) {
        const TfRun *run = vec_at(&side->runs, k);
        if (tf_info_line_at(info, run->start) == nullptr) {
            continue;
        }
        const Vec *pieces = pieces_of(shapes, &compare->arena, machine, run, starts,
                                      start_count);
        for (size_t p = 0; p < pieces->count; p++) {
            const Piece *piece = vec_at(pieces, p);
            TfStep *step = vec_push(&side->steps);
            *step = (TfStep){ .tick = run->tick + piece->first,
                              .end = run->tick + piece->first + piece->count,
                              .start = piece->start, .last = piece->last,
                              .segment = run->segment, .run = k };
        }
    }
}

static uint64_t *keys_of(Arena *arena, const TfSide *side) {
    uint64_t *keys = arena_alloc(arena, sizeof *keys * (side->steps.count + 1));
    for (size_t i = 0; i < side->steps.count; i++) {
        const TfStep *step = vec_at(&side->steps, i);
        keys[i] = step->start;
    }
    return keys;
}

static const TfStep *step_of(const TfCompare *compare, int side, int64_t index) {
    return vec_at(&compare->side[side].steps, (size_t)index);
}

static void find_only(TfCompare *compare) {
    vec_init(&compare->only, &compare->arena, sizeof(TfOnly));
    TfOnly *open = nullptr;
    for (size_t c = 0; c < compare->columns.count; c++) {
        const TfAlignColumn *column = vec_at(&compare->columns, c);
        if (column->a >= 0 && column->b >= 0) {
            open = nullptr;
            continue;
        }
        int side = column->a >= 0 ? TF_SIDE_A : TF_SIDE_B;
        const TfStep *step = step_of(compare, side, side == TF_SIDE_A ? column->a : column->b);
        if (open != nullptr && open->side == side) {
            open->column_count += 1;
            open->to = step->end;
            open->last = step->last;
            continue;
        }
        open = vec_push(&compare->only);
        *open = (TfOnly){ .side = side, .first_column = c, .column_count = 1,
                          .from = step->tick, .to = step->end, .start = step->start,
                          .last = step->last };
    }
}

/* ------------------------------------------------------------------ values */

/* A memory image of one stretch, moved forward through the journal. */
typedef struct {
    const TfRecording *recording;
    uint8_t *memory;
    uint8_t *written;           /* 1 = written inside the stretch, before `applied_to` */
    uint64_t from;
    uint64_t applied_to;        /* every write of an earlier tick is in `memory` */
    TfRecord record;            /* the next record to look at */
    bool has_record;
} Cursor;

static void cursor_init(Cursor *cursor, Arena *arena, const TfRecording *recording,
                        uint64_t from) {
    cursor->recording = recording;
    cursor->memory = arena_alloc(arena, recording->memory_size);
    memcpy(cursor->memory, recording->base, recording->memory_size);
    cursor->written = arena_alloc(arena, recording->memory_size);
    memset(cursor->written, 0, recording->memory_size);
    cursor->from = from;
    cursor->applied_to = recording->base_tick;
    cursor->has_record = tf_recording_first(recording, &cursor->record);
}

/* Applies the writes made before `tick`; false if the cursor is already past it. */
static bool cursor_advance(Cursor *cursor, uint64_t tick) {
    if (tick < cursor->applied_to) {
        return false;
    }
    const TfRecording *recording = cursor->recording;
    while (cursor->has_record) {
        if (cursor->record.kind == TF_RECORD_WRITE) {
            TfWrite write;
            tf_recording_write(recording, &cursor->record, &write);
            if (write.tick >= tick) {
                break;
            }
            if (write.address >= recording->memory_start
                && write.address - recording->memory_start + write.size
                       <= recording->memory_size) {
                size_t offset = (size_t)(write.address - recording->memory_start);
                tf_recording_read(recording, write.data, cursor->memory + offset, write.size);
                if (write.tick >= cursor->from) {
                    memset(cursor->written + offset, 1, write.size);
                }
            }
        }
        cursor->has_record = tf_recording_next(recording, &cursor->record);
    }
    cursor->applied_to = tick;
    return true;
}

/* The value of `symbol` at `tick` and whether the stretch wrote it before. */
static bool read_value(Cursor *cursor, const TfSymbol *symbol, size_t size, uint64_t tick,
                       uint8_t *value, bool *written) {
    const TfRecording *recording = cursor->recording;
    if (symbol->address < recording->memory_start
        || symbol->address - recording->memory_start + size > recording->memory_size) {
        return false;
    }
    size_t offset = (size_t)(symbol->address - recording->memory_start);
    if (!cursor_advance(cursor, tick)) {
        *written = false;
        return tf_replay_value(recording, tick, symbol->address, size, value);
    }
    memcpy(value, cursor->memory + offset, size);
    *written = memchr(cursor->written + offset, 1, size) != nullptr;
    return true;
}

/* The tick at which the step runs the instruction at `address` (false if it does not). */
static bool tick_in_step(const TfCompare *compare, const TfMachine *machine, int side,
                         const TfStep *step, uint64_t address, uint64_t *tick) {
    if (address < step->start || address > step->last) {
        return false;
    }
    const TfRun *run = vec_at(&compare->side[side].runs, step->run);
    int64_t index = machine->index_in_run(machine->context, run, address);
    if (index < 0 || run->tick + (uint64_t)index < step->tick
        || run->tick + (uint64_t)index >= step->end) {
        return false;
    }
    *tick = run->tick + (uint64_t)index;
    return true;
}

/* What the function around `at` does with `symbol` (index, address, condition, loop). */
static uint8_t uses_in_function(Map *cache, Arena *arena, const TfInfo *info, uint64_t at,
                                Str symbol) {
    const TfSymbol *function;
    uint64_t end;
    uint64_t start = at;
    if (tf_info_function_at(info, at, &function, &end)) {
        start = function->address;
    } else {
        end = at + 1;
    }
    Str key = str_format(arena, "%llu:%.*s", (unsigned long long)start, STR_PRINT(symbol));
    uintptr_t cached = (uintptr_t)map_get(cache, key);
    if (cached != 0) {
        return (uint8_t)(cached - 1);
    }
    uint8_t uses = 0;
    for (size_t f = first_fact_from(info, start); f < info->facts.count; f++) {
        const TfFact *fact = vec_at(&info->facts, f);
        if (fact->address >= end) {
            break;
        }
        if (str_equal(fact->symbol, symbol)) {
            uses |= fact->flags & (TF_FACT_HARM | TF_FACT_LOOP);
        }
    }
    map_put(cache, key, (void *)(uintptr_t)(uses + 1));
    return uses;
}

enum { SYMBOL_HIDDEN = 1, SYMBOL_REPORTED = 2 };

static void find_divergences(TfCompare *compare, const TfRecording *recording,
                             const TfInfo *info, const TfMachine *machine) {
    Arena *arena = &compare->arena;
    vec_init(&compare->divergences, arena, sizeof(TfDivergence));
    Vec found;                  /* every first difference, harmful or not */
    vec_init(&found, arena, sizeof(TfDivergence));
    Map status;                 /* symbol name -> SYMBOL_* */
    map_init(&status, arena);
    Map uses_cache;
    map_init(&uses_cache, arena);
    Cursor cursor[2];
    cursor_init(&cursor[TF_SIDE_A], arena, recording, compare->side[TF_SIDE_A].span.from);
    cursor_init(&cursor[TF_SIDE_B], arena, recording, compare->side[TF_SIDE_B].span.from);

    for (size_t c = 0; c < compare->columns.count; c++) {
        const TfAlignColumn *column = vec_at(&compare->columns, c);
        if (column->a < 0 || column->b < 0) {
            continue;
        }
        const TfStep *steps[2] = { step_of(compare, TF_SIDE_A, column->a),
                                   step_of(compare, TF_SIDE_B, column->b) };
        for (size_t f = first_fact_from(info, steps[0]->start); f < info->facts.count; f++) {
            const TfFact *fact = vec_at(&info->facts, f);
            if (fact->address > steps[0]->last) {
                break;
            }
            uintptr_t state = (uintptr_t)map_get(&status, fact->symbol);
            const TfSymbol *symbol = tf_info_symbol(info, fact->symbol);
            /* an instruction that also writes the variable (inc [x]) only carries the value
               on: the reads after it judge the value it left */
            if ((fact->flags & TF_FACT_READ) == 0 || (fact->flags & TF_FACT_WRITE) != 0
                || state == SYMBOL_REPORTED || symbol == nullptr) {
                continue;
            }
            TfDivergence seen = { .symbol = symbol, .at = fact->address, .column = c,
                                  .only = -1 };
            seen.size = symbol->size < 1 ? 1
                        : symbol->size > TF_COMPARE_VALUE_MAX ? TF_COMPARE_VALUE_MAX
                        : (size_t)symbol->size;
            bool is_read = true;
            for (int s = 0; s < 2 && is_read; s++) {
                is_read = tick_in_step(compare, machine, s, steps[s], fact->address,
                                       &seen.tick[s])
                          && read_value(&cursor[s], symbol, seen.size, seen.tick[s],
                                        seen.value[s], &seen.written[s]);
            }
            if (!is_read || memcmp(seen.value[0], seen.value[1], seen.size) == 0) {
                continue;
            }
            seen.uses = uses_in_function(&uses_cache, arena, info, fact->address,
                                         symbol->name);
            bool is_inherited = !seen.written[0] || !seen.written[1];
            if ((seen.uses & TF_FACT_HARM) != 0 && is_inherited) {
                *(TfDivergence *)vec_push(&compare->divergences) = seen;
                map_put(&status, symbol->name, (void *)(uintptr_t)SYMBOL_REPORTED);
            } else if (state == 0) {
                *(TfDivergence *)vec_push(&found) = seen;
                map_put(&status, symbol->name, (void *)(uintptr_t)SYMBOL_HIDDEN);
            }
        }
    }
    vec_init(&compare->hidden, arena, sizeof(TfDivergence));
    for (size_t i = 0; i < found.count; i++) {
        const TfDivergence *seen = vec_at(&found, i);
        if ((uintptr_t)map_get(&status, seen->symbol->name) == SYMBOL_HIDDEN) {
            *(TfDivergence *)vec_push(&compare->hidden) = *seen;
        }
    }
    /* each reported divergence leads to the code that only one stretch ran after it, in the
       same function, if any */
    for (size_t d = 0; d < compare->divergences.count; d++) {
        TfDivergence *divergence = vec_at(&compare->divergences, d);
        const TfSymbol *function;
        uint64_t end;
        bool has_function = tf_info_function_at(info, divergence->at, &function, &end);
        for (size_t o = 0; o < compare->only.count; o++) {
            const TfOnly *only = vec_at(&compare->only, o);
            if (only->first_column > divergence->column
                && (!has_function || (only->start >= function->address && only->start < end))) {
                divergence->only = (int64_t)o;
                break;
            }
        }
    }
}

/* ------------------------------------------------------------------ moved writes */

constexpr size_t MAX_MOVED_CANDIDATES = 64;     /* per divergence */

/* An instruction both stretches ran that takes its address from a divergent variable. */
typedef struct {
    size_t divergence;
    size_t column;
    uint64_t at;
    uint64_t tick[2];
} MovedCandidate;

/* The index of `tick` in the sorted `ticks`, or `count`. */
static size_t tick_index(const uint64_t *ticks, size_t count, uint64_t tick) {
    size_t low = 0;
    size_t high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (ticks[middle] < tick) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low < count && ticks[low] == tick ? low : count;
}

static void moved_candidates(const TfCompare *compare, const TfInfo *info,
                             const TfMachine *machine, size_t d, Vec *candidates) {
    const TfDivergence *divergence = vec_at(&compare->divergences, d);
    const TfSymbol *function;
    uint64_t end;
    bool has_function = tf_info_function_at(info, divergence->at, &function, &end);
    size_t found = 0;
    for (size_t c = divergence->column; c < compare->columns.count; c++) {
        const TfAlignColumn *column = vec_at(&compare->columns, c);
        if (column->a < 0 || column->b < 0) {
            continue;
        }
        const TfStep *steps[2] = { step_of(compare, TF_SIDE_A, column->a),
                                   step_of(compare, TF_SIDE_B, column->b) };
        if (has_function && (steps[0]->start < function->address || steps[0]->start >= end)) {
            continue;           /* a call made from the function: its own code */
        }
        for (size_t f = first_fact_from(info, steps[0]->start); f < info->facts.count; f++) {
            const TfFact *fact = vec_at(&info->facts, f);
            if (fact->address > steps[0]->last) {
                break;
            }
            if ((fact->flags & (TF_FACT_INDEX | TF_FACT_POINTER)) == 0
                || !str_equal(fact->symbol, divergence->symbol->name)) {
                continue;
            }
            MovedCandidate candidate = { .divergence = d, .column = c, .at = fact->address };
            bool is_run = true;
            for (int s = 0; s < 2 && is_run; s++) {
                is_run = tick_in_step(compare, machine, s, steps[s], fact->address,
                                      &candidate.tick[s])
                         && candidate.tick[s] > divergence->tick[s];
            }
            if (is_run) {
                *(MovedCandidate *)vec_push(candidates) = candidate;
                if (++found == MAX_MOVED_CANDIDATES) {
                    return;
                }
            }
        }
    }
}

/* Fills TfDivergence.moved: candidates first, then one pass over the journal for the writes
   made at their ticks. */
static void find_moved_writes(TfCompare *compare, const TfRecording *recording,
                              const TfInfo *info, const TfMachine *machine) {
    Arena *arena = &compare->arena;
    Vec candidates;
    vec_init(&candidates, arena, sizeof(MovedCandidate));
    for (size_t d = 0; d < compare->divergences.count; d++) {
        moved_candidates(compare, info, machine, d, &candidates);
    }
    if (candidates.count == 0) {
        return;
    }
    size_t count = 0;
    uint64_t *ticks = arena_alloc(arena, sizeof *ticks * candidates.count * 2);
    for (size_t i = 0; i < candidates.count; i++) {
        const MovedCandidate *candidate = vec_at(&candidates, i);
        ticks[count++] = candidate->tick[0];
        ticks[count++] = candidate->tick[1];
    }
    qsort(ticks, count, sizeof *ticks, compare_addresses);
    size_t unique = 0;
    for (size_t i = 0; i < count; i++) {
        if (unique == 0 || ticks[unique - 1] != ticks[i]) {
            ticks[unique++] = ticks[i];
        }
    }
    TfWrite *writes = arena_alloc(arena, sizeof *writes * unique);
    bool *has_write = arena_alloc(arena, sizeof *has_write * unique);
    TfRecord record;
    bool more = tf_recording_first(recording, &record);
    while (more) {
        if (record.kind == TF_RECORD_WRITE) {
            TfWrite write;
            tf_recording_write(recording, &record, &write);
            if (write.tick > ticks[unique - 1]) {
                break;
            }
            size_t i = tick_index(ticks, unique, write.tick);
            if (i < unique && !has_write[i] && write.origin == TF_ORIGIN_PROGRAM) {
                writes[i] = write;
                has_write[i] = true;
            }
        }
        more = tf_recording_next(recording, &record);
    }
    for (size_t i = 0; i < candidates.count; i++) {
        const MovedCandidate *candidate = vec_at(&candidates, i);
        TfDivergence *divergence = vec_at(&compare->divergences, candidate->divergence);
        if (divergence->moved.is_found) {
            continue;
        }
        size_t a = tick_index(ticks, unique, candidate->tick[0]);
        size_t b = tick_index(ticks, unique, candidate->tick[1]);
        if (!has_write[a] || !has_write[b] || writes[a].at != candidate->at
            || writes[b].at != candidate->at || writes[a].address == writes[b].address) {
            continue;
        }
        divergence->moved = (TfMovedWrite){ .is_found = true, .at = candidate->at,
                                            .column = candidate->column,
                                            .write = { writes[a], writes[b] } };
    }
}

/* ------------------------------------------------------------------ building */

void tf_compare_free(TfCompare *compare) {
    if (compare->is_built) {
        arena_free(&compare->arena);
    }
    memset(compare, 0, sizeof *compare);
}

bool tf_compare_is_current(const TfCompare *compare, const TfRecording *recording) {
    return compare->is_built && compare->recording == recording
           && compare->first == recording->first && compare->end == recording->end
           && compare->now_tick == recording->now_tick;
}

void tf_compare_build(TfCompare *compare, const TfRecording *recording, const TfInfo *info,
                      const TfMachine *machine, TfSpan a, TfSpan b) {
    tf_compare_build_with(compare, recording, info, machine, a, b, TF_COMPARE_MAX_RUNS);
}

void tf_compare_build_with(TfCompare *compare, const TfRecording *recording, const TfInfo *info,
                           const TfMachine *machine, TfSpan a, TfSpan b, size_t max_runs) {
    if (max_runs == 0) {
        max_runs = TF_COMPARE_MAX_RUNS;
    }
    tf_compare_free(compare);
    arena_init(&compare->arena, 1u << 20);
    compare->is_built = true;
    compare->recording = recording;
    compare->first = recording->first;
    compare->end = recording->end;
    compare->now_tick = recording->now_tick;
    TfSpan spans[2] = { a, b };
    for (int s = 0; s < 2; s++) {
        TfSide *side = &compare->side[s];
        side->span = spans[s];
        side->is_truncated = tf_replay_runs(recording, &compare->arena, spans[s].from,
                                            spans[s].to, max_runs, &side->runs);
        side->aligned_to = spans[s].to;
        if (side->is_truncated && side->runs.count > 0) {
            const TfRun *last = vec_at(&side->runs, side->runs.count - 1);
            uint64_t end = last->tick + last->count;
            side->aligned_to = end < spans[s].to ? end : spans[s].to;
        }
    }
    size_t start_count;
    uint64_t *starts = run_starts(&compare->arena, compare->side, &start_count);
    Map shapes;
    map_init(&shapes, &compare->arena);
    build_steps(compare, TF_SIDE_A, info, machine, &shapes, starts, start_count);
    build_steps(compare, TF_SIDE_B, info, machine, &shapes, starts, start_count);

    uint64_t *keys_a = keys_of(&compare->arena, &compare->side[TF_SIDE_A]);
    uint64_t *keys_b = keys_of(&compare->arena, &compare->side[TF_SIDE_B]);
    tf_align(&compare->arena, keys_a, compare->side[TF_SIDE_A].steps.count, keys_b,
             compare->side[TF_SIDE_B].steps.count, &compare->columns);
    for (int s = 0; s < 2; s++) {
        TfSide *side = &compare->side[s];
        side->column_of = arena_alloc(&compare->arena,
                                      sizeof *side->column_of * (side->steps.count + 1));
    }
    for (size_t c = 0; c < compare->columns.count; c++) {
        const TfAlignColumn *column = vec_at(&compare->columns, c);
        if (column->a >= 0) {
            compare->side[TF_SIDE_A].column_of[column->a] = c;
        }
        if (column->b >= 0) {
            compare->side[TF_SIDE_B].column_of[column->b] = c;
        }
    }
    find_only(compare);
    find_divergences(compare, recording, info, machine);
    find_moved_writes(compare, recording, info, machine);
}

/* ------------------------------------------------------------------ moving in it */

bool tf_compare_step_at(const TfCompare *compare, int side, uint64_t tick, size_t *step) {
    const Vec *steps = &compare->side[side].steps;
    size_t low = 0;
    size_t high = steps->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (((const TfStep *)vec_at(steps, middle))->tick <= tick) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (low == 0) {
        return false;
    }
    *step = low - 1;
    return true;
}

uint64_t tf_compare_other_tick(const TfCompare *compare, int side, uint64_t tick) {
    int other = 1 - side;
    size_t index;
    if (!tf_compare_step_at(compare, side, tick, &index)) {
        return compare->side[other].span.from;
    }
    size_t c = compare->side[side].column_of[index];
    const TfAlignColumn *column = vec_at(&compare->columns, c);
    int64_t mine = other == TF_SIDE_A ? column->a : column->b;
    if (mine >= 0) {
        const TfStep *here = step_of(compare, side, (int64_t)index);
        const TfStep *there = step_of(compare, other, mine);
        uint64_t lined = there->tick + (tick > here->tick ? tick - here->tick : 0);
        return lined < there->end ? lined : there->end - 1;
    }
    while (c-- > 0) {
        column = vec_at(&compare->columns, c);
        mine = other == TF_SIDE_A ? column->a : column->b;
        if (mine >= 0) {
            return step_of(compare, other, mine)->end - 1;
        }
    }
    return compare->side[other].span.from;
}
