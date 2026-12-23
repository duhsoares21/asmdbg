/*
 * server/timeflow_outside.c — the writes the journal of an x86-64 recording does not see
 * (phase FX4b2). See timeflow.h.
 *
 * The instrumentation journals the stores of the project's code only. A DLL that fills a
 * structure the program passed to it (SDL_PollEvent(&event)), the CRT before main, another
 * thread, or a project instruction the instrumentation cannot record (rep movsb, a wide
 * vector store) change memory without a record, and the recording would show the old value.
 *
 * At every cooperative pause the program waits at its frame marker, so its memory can be
 * read and compared with what the recording rebuilds for that tick. Every difference is put
 * into the recording as a TF_ORIGIN_OUTSIDE write seen from the pause (from there the value
 * is exact) and noted in the info with the stretch in which it must have happened: after the
 * last recorded write of those bytes, after the previous pause (where they were compared),
 * and not before the oldest tick the ring keeps. The ring is read anew at every pause, so the
 * differences are kept by the server and put back each time (tfx_ring_read_with); when the
 * ring's base moves past one, the bytes the previous recording had at the new base tick go
 * into the base instead.
 *
 * Who wrote it is not known, only who may have: the hidden writers of the info (calls
 * outside the project that got the variable's address, instructions whose writes are not
 * journaled) that ran in that stretch. flow_last_write lists them, latest first.
 */
#include "server/timeflow.h"

#include <stdlib.h>
#include <string.h>

#include "base/remote_thread.h"
#include "server/protocol.h"
#include "timeflow/replay.h"

constexpr size_t MAX_REGION = 4096;         /* TF_VALUE_MAX: one value question */
constexpr uint64_t JOIN_GAP = 8;            /* bytes of no symbol closer than this join */
constexpr size_t MAX_WRITERS = 8;

/* The recorded memory at `tick` (the base and every write before it). */
static void memory_at(const TfRecording *recording, uint64_t tick, uint8_t *memory) {
    memcpy(memory, recording->base, recording->memory_size);
    TfRecord record;
    bool more = tf_recording_first(recording, &record);
    while (more) {
        if (record.kind == TF_RECORD_WRITE) {
            TfWrite write;
            tf_recording_write(recording, &record, &write);
            if (write.tick >= tick) {
                break;
            }
            uint64_t start = recording->memory_start;
            uint64_t end = start + recording->memory_size;
            uint64_t from = write.address > start ? write.address : start;
            uint64_t to = write.address + write.size < end ? write.address + write.size : end;
            if (from < to) {
                tf_recording_read(recording, write.data + (from - write.address),
                                  memory + (from - start), (size_t)(to - from));
            }
        }
        more = tf_recording_next(recording, &record);
    }
}

Vec timeflow_outside_rebase(Server *server, Arena *arena, uint64_t base_tick) {
    Vec fixes;
    vec_init(&fixes, arena, sizeof(TfxOutside));
    Vec *outside = &server->flow_x64_outside;
    Vec *patched = &server->flow_x64_patched;
    size_t covered = 0;
    while (covered < outside->count
           && ((TfxOutside *)vec_at(outside, covered))->tick <= base_tick) {
        covered++;
    }
    /* The runtime keeps its base by applying the records it drops, so it never has these
       bytes: every read puts them in again, as the last recording had them at the new
       base tick. */
    for (size_t i = 0; i < covered; i++) {
        const TfxOutside *change = vec_at(outside, i);
        bool is_known = false;
        for (size_t p = 0; p < patched->count && !is_known; p++) {
            const TfxOutside *range = vec_at(patched, p);
            is_known = range->address == change->address && range->size == change->size;
        }
        if (!is_known) {
            *(TfxOutside *)vec_push(patched) = (TfxOutside){ 0, change->address, change->size,
                                                             nullptr };
        }
    }
    memmove(outside->items, (TfxOutside *)outside->items + covered,
            (outside->count - covered) * sizeof(TfxOutside));
    outside->count -= covered;
    if (patched->count == 0) {
        return fixes;
    }
    const TfRecording *old = &server->flow_x64_recording;
    if (!server->has_flow_x64_recording || !tf_replay_covers(old, base_tick)) {
        patched->count = 0;     /* the whole ring went by: what they held is lost with it */
        return fixes;
    }
    uint8_t *memory = arena_alloc(arena, old->memory_size);
    memory_at(old, base_tick, memory);
    for (size_t i = 0; i < patched->count; i++) {
        TfxOutside *fix = vec_push(&fixes);
        *fix = *(const TfxOutside *)vec_at(patched, i);
        fix->bytes = memory + (fix->address - old->memory_start);
    }
    return fixes;
}

/* The data symbol of the map that holds the byte at `rva` (index), or -1. */
static int64_t symbol_at(const TfxMap *map, uint64_t rva) {
    size_t low = 0;
    size_t high = map->symbols.count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        if (((const TfxSymbol *)vec_at(&map->symbols, middle))->rva <= rva) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (low == 0) {
        return -1;
    }
    const TfxSymbol *symbol = vec_at(&map->symbols, low - 1);
    return rva < (uint64_t)symbol->rva + symbol->size ? (int64_t)(low - 1) : -1;
}

typedef struct {
    uint64_t start;             /* offset in the recorded memory */
    uint64_t end;
    uint64_t oldest;            /* the smallest tick + 1 of the last recorded write of each
                                   changed byte (0: one was never written) */
} Region;

/* The changed bytes, in regions: those of one symbol together (with the unchanged bytes
   between them), bytes of no symbol joined when close, none larger than MAX_REGION. */
static Vec find_regions(Arena *arena, const TfxMap *map, uint64_t image_base,
                        uint64_t memory_start, const uint8_t *real, const uint8_t *rebuilt,
                        size_t size) {
    Vec regions;
    vec_init(&regions, arena, sizeof(Region));
    int64_t current_symbol = -2;
    Region *region = nullptr;
    for (size_t at = 0; at < size; at++) {
        if (real[at] == rebuilt[at]) {
            continue;
        }
        uint64_t rva = memory_start + at - image_base;
        int64_t symbol = symbol_at(map, rva);
        bool joins = region != nullptr && symbol == current_symbol
                     && at + 1 - region->start <= MAX_REGION
                     && (symbol >= 0 || at - region->end < JOIN_GAP);
        if (!joins) {
            region = vec_push(&regions);
            *region = (Region){ .start = at };
            current_symbol = symbol;
        }
        region->end = at + 1;
    }
    return regions;
}

/* For each region, the tick + 1 of the last recorded write of each changed byte, walking
   the journal back: `oldest` = the smallest of them (0 when some byte was never written). */
static void last_writes(const TfRecording *recording, Arena *arena, Vec *regions,
                        const uint8_t *real, const uint8_t *rebuilt) {
    size_t pending = 0;
    Vec seen;                   /* uint8_t per byte of each region: its write was found */
    vec_init(&seen, arena, sizeof(uint8_t *));
    for (size_t r = 0; r < regions->count; r++) {
        Region *region = vec_at(regions, r);
        uint8_t *flags = arena_alloc(arena, region->end - region->start);
        for (uint64_t at = region->start; at < region->end; at++) {
            flags[at - region->start] = real[at] == rebuilt[at];
            pending += real[at] != rebuilt[at];
        }
        *(uint8_t **)vec_push(&seen) = flags;
        region->oldest = UINT64_MAX;
    }
    TfRecord record;
    bool more = tf_recording_last(recording, &record);
    while (more && pending > 0) {
        if (record.kind == TF_RECORD_WRITE) {
            TfWrite write;
            tf_recording_write(recording, &record, &write);
            uint64_t from = write.address - recording->memory_start;
            uint64_t to = from + write.size;
            for (size_t r = 0; r < regions->count; r++) {
                Region *region = vec_at(regions, r);
                uint8_t *flags = *(uint8_t **)vec_at(&seen, r);
                uint64_t start = from > region->start ? from : region->start;
                uint64_t end = to < region->end ? to : region->end;
                for (uint64_t at = start; at < end; at++) {
                    if (!flags[at - region->start]) {
                        flags[at - region->start] = 1;
                        pending -= 1;
                        region->oldest = write.tick + 1 < region->oldest ? write.tick + 1
                                                                         : region->oldest;
                    }
                }
            }
        }
        more = tf_recording_previous(recording, &record);
    }
    for (size_t r = 0; r < regions->count; r++) {
        Region *region = vec_at(regions, r);
        uint8_t *flags = *(uint8_t **)vec_at(&seen, r);
        for (uint64_t at = region->start; at < region->end; at++) {
            if (!flags[at - region->start]) {
                region->oldest = 0;         /* never written in what the ring keeps */
            }
        }
    }
}

void timeflow_outside_verify(Server *server) {
    TfRecording *recording = &server->flow_x64_recording;
    const TfxHeader *header = server->flow_x64_ring.header;
    uint64_t pause = recording->now_tick;
    if (pause == 0 || pause <= recording->base_tick) {
        return;
    }
    size_t size = recording->memory_size;
    Arena scratch;
    arena_init(&scratch, 64 * 1024);
    uint8_t *real = arena_alloc(&scratch, size);
    uint8_t *rebuilt = arena_alloc(&scratch, size);
    Error ignored;
    if (!remote_memory_read(process_id(&server->flow_x64_process), recording->memory_start,
                            real, size, &ignored)) {
        arena_free(&scratch);
        return;
    }
    memory_at(recording, pause, rebuilt);
    /* The recorder's own variables change at every frame and are nobody's business. */
    uint64_t own = header->own_address;
    uint64_t end = recording->memory_start + size;
    if (own >= recording->memory_start && own + header->own_size <= end) {
        uint64_t at = own - recording->memory_start;
        memcpy(real + at, rebuilt + at, header->own_size);
    }
    Vec regions = find_regions(&scratch, &server->flow_x64_map, header->image_base,
                               recording->memory_start, real, rebuilt, size);
    last_writes(recording, &scratch, &regions, real, rebuilt);
    uint64_t verified = server->has_flow_x64_verified ? server->flow_x64_verified + 1 : 0;
    for (size_t r = 0; r < regions.count; r++) {
        const Region *region = vec_at(&regions, r);
        uint64_t address = recording->memory_start + region->start;
        uint32_t length = (uint32_t)(region->end - region->start);
        uint64_t since = region->oldest > verified ? region->oldest : verified;
        bool since_start = since <= recording->base_tick && recording->base_tick > 0;
        since = since > recording->base_tick ? since : recording->base_tick;
        tf_recording_add_write(recording, pause - 1, 0, address, TF_ORIGIN_OUTSIDE,
                               real + region->start, length);
        TfxOutside *kept = vec_push(&server->flow_x64_outside);
        uint8_t *bytes = arena_alloc(&server->flow_x64_arena, length);
        memcpy(bytes, real + region->start, length);
        *kept = (TfxOutside){ pause, address, length, bytes };
        TfOutside noted = { .tick = pause, .address = address, .size = length,
                            .since = since, .since_start = since_start };
        tf_info_add_outside(&server->flow_x64_info, &noted);
    }
    server->has_flow_x64_verified = true;
    server->flow_x64_verified = pause;
    arena_free(&scratch);
}

/* ------------------------------------------------------------------ who may have written */

static bool overlaps(uint64_t start, uint64_t size, uint64_t other, uint64_t other_size) {
    return start < other + other_size && other < start + size;
}

/* The variable that holds `address` (the smallest data symbol around it), or nullptr. */
static const TfSymbol *symbol_holding(const TfInfo *info, const TfRecording *recording,
                                      uint64_t address) {
    const TfSymbol *best = nullptr;
    for (size_t i = 0; i < info->symbols.count; i++) {
        const TfSymbol *symbol = vec_at(&info->symbols, i);
        bool is_data = symbol->address >= recording->memory_start
                       && symbol->address < recording->memory_start + recording->memory_size;
        if (is_data && address >= symbol->address && address < symbol->address + symbol->size
            && (best == nullptr || symbol->size < best->size)) {
            best = symbol;
        }
    }
    return best;
}

typedef struct {
    const TfHiddenWriter *writer;
    Str symbol;                 /* the variable its fact names; empty: computed target */
    uint64_t passes;
    uint64_t last;
} Candidate;

/* The facts at `address` of the kind that links a hidden writer to a variable. */
static void linked_symbols(const TfInfo *info, uint64_t address, uint8_t flag, Arena *arena,
                           Vec *names) {
    vec_init(names, arena, sizeof(Str));
    for (size_t i = 0; i < info->facts.count; i++) {
        const TfFact *fact = vec_at(&info->facts, i);
        if (fact->address == address && (fact->flags & flag) != 0) {
            *(Str *)vec_push(names) = fact->symbol;
        }
    }
}

/* The hidden writers that may have written [address, address + size): a call that got the
   address of a variable there, an unseen instruction whose fact writes one, or one whose
   target is computed (no variable named). */
static Vec candidates_for(const TimeflowView *view, Arena *arena, uint64_t address,
                          size_t size) {
    Vec found;
    vec_init(&found, arena, sizeof(Candidate));
    const TfInfo *info = view->info;
    for (size_t i = 0; i < info->hidden.count; i++) {
        const TfHiddenWriter *writer = vec_at(&info->hidden, i);
        uint8_t flag = writer->kind == TF_HIDDEN_CALL ? TF_FACT_PASSED : TF_FACT_WRITE;
        Vec names;
        linked_symbols(info, writer->address, flag, arena, &names);
        Str match = { 0 };
        bool matches = writer->kind == TF_HIDDEN_UNSEEN && names.count == 0;
        for (size_t n = 0; n < names.count && !matches; n++) {
            const TfSymbol *symbol = tf_info_symbol(info, *(Str *)vec_at(&names, n));
            if (symbol != nullptr && overlaps(symbol->address, symbol->size, address, size)) {
                matches = true;
                match = symbol->name;
            }
        }
        if (matches) {
            *(Candidate *)vec_push(&found) = (Candidate){ .writer = writer, .symbol = match };
        }
    }
    return found;
}

/* Counts the executions of the candidates in one run that fall in [from, to). */
static void count_in_run(const TimeflowView *view, const TfRun *run, Vec *candidates,
                         uint64_t from, uint64_t to) {
    for (size_t c = 0; c < candidates->count; c++) {
        Candidate *candidate = vec_at(candidates, c);
        uint64_t at = candidate->writer->address;
        if (at < run->start || at > run->last) {
            continue;
        }
        int64_t position = timeflow_index_in_run((void *)view, run, at);
        uint64_t tick = run->tick + (uint64_t)position;
        if (position >= 0 && tick >= from && tick < to) {
            candidate->passes += 1;
            candidate->last = tick;
        }
    }
}

/* Counts the executions of each candidate in [from, to), starting at the run mark of the
   index before `from`. */
static void count_passes(const TimeflowView *view, const TfIndex *index, Vec *candidates,
                         uint64_t from, uint64_t to) {
    const TfRecording *recording = view->recording;
    TfRecord record;
    bool more = tf_recording_first(recording, &record);
    for (size_t m = 0; m < index->run_marks.count && more; m++) {
        const TfRunMark *mark = vec_at(&index->run_marks, m);
        if (mark->tick > from) {
            break;
        }
        record = mark->record;
    }
    bool is_past = false;
    for (; more && !is_past; more = tf_recording_next(recording, &record)) {
        if (record.kind != TF_RECORD_RUN) {
            continue;
        }
        TfRun run;
        tf_recording_run(recording, &record, &run);
        is_past = run.tick >= to;
        if (!is_past && run.tick + run.count > from) {
            count_in_run(view, &run, candidates, from, to);
        }
    }
    if (!is_past && recording->has_open) {
        count_in_run(view, &recording->open, candidates, from, to);
    }
}

/* The ones linked to the variable first (a computed target may be anywhere), then the
   latest. */
static int compare_candidates(const void *a, const void *b) {
    const Candidate *x = a;
    const Candidate *y = b;
    bool x_named = x->symbol.length > 0;
    bool y_named = y->symbol.length > 0;
    if (x_named != y_named) {
        return x_named ? -1 : 1;
    }
    return x->last > y->last ? -1 : x->last < y->last ? 1 : 0;
}

static Value *writers_value(const TimeflowView *view, const TfIndex *index, Arena *arena,
                            uint64_t address, size_t size, uint64_t since, uint64_t pause) {
    Vec candidates = candidates_for(view, arena, address, size);
    count_passes(view, index, &candidates, since > 0 ? since - 1 : 0, pause);
    size_t kept = 0;
    for (size_t c = 0; c < candidates.count; c++) {
        Candidate *candidate = vec_at(&candidates, c);
        if (candidate->passes > 0) {
            *(Candidate *)vec_at(&candidates, kept++) = *candidate;
        }
    }
    candidates.count = kept;
    qsort(candidates.items, candidates.count, sizeof(Candidate), compare_candidates);
    Value *list = value_new_array(arena);
    for (size_t c = 0; c < candidates.count && c < MAX_WRITERS; c++) {
        const Candidate *candidate = vec_at(&candidates, c);
        const TfHiddenWriter *writer = candidate->writer;
        Value *item = value_new_object(arena);
        protocol_set_string(item, arena, "kind",
                            writer->kind == TF_HIDDEN_CALL ? STR_LIT("call") : STR_LIT("unseen"));
        protocol_set_unsigned(item, arena, "addr", writer->address);
        timeflow_set_place(view, item, arena, writer->address);
        protocol_set_string_or_null(item, arena, "callee", writer->callee);
        protocol_set_string_or_null(item, arena, "library", writer->library);
        protocol_set_string_or_null(item, arena, "symbol", candidate->symbol);
        protocol_set_unsigned(item, arena, "passes", candidate->passes);
        protocol_set_unsigned(item, arena, "last_tick", candidate->last);
        value_array_push(list, item);
    }
    return list;
}

void timeflow_outside_explain(const TimeflowView *view, const TfIndex *index, Arena *arena,
                              uint64_t address, size_t size, uint64_t tick, Value *result) {
    const TfInfo *info = view->info;
    const TfRecording *recording = view->recording;
    /* The change that made the value (its pause is the latest at or before `tick`), else
       one whose stretch holds `tick` (the value shown may still be the old one). */
    const TfOutside *chosen = nullptr;
    bool is_written = false;
    for (size_t i = 0; i < info->outside.count; i++) {
        const TfOutside *outside = vec_at(&info->outside, i);
        if (!overlaps(outside->address, outside->size, address, size)
            || outside->tick <= recording->base_tick) {
            continue;
        }
        if (outside->since <= tick && tick < outside->tick) {
            chosen = outside;
            is_written = false;
            break;
        }
        if (outside->tick <= tick) {
            TfWrite write;
            bool is_last = tf_index_last_write(index, tick, address, size, &write)
                           && write.origin == TF_ORIGIN_OUTSIDE && write.tick + 1 == outside->tick;
            if (is_last) {
                chosen = outside;
                is_written = true;
            }
        }
    }
    if (chosen == nullptr) {
        return;
    }
    Value *object = value_new_object(arena);
    protocol_set_bool(object, arena, "written", is_written);
    protocol_set_unsigned(object, arena, "since", chosen->since);
    protocol_set_unsigned(object, arena, "tick", chosen->tick);
    protocol_set_bool(object, arena, "since_start", chosen->since_start);
    protocol_set(object, "writers",
                 writers_value(view, index, arena, chosen->address, chosen->size, chosen->since,
                               chosen->tick));
    protocol_set(result, "outside", object);
}

bool timeflow_outside(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                      Value **result, Error *error) {
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < view.info->outside.count; i++) {
        const TfOutside *outside = vec_at(&view.info->outside, i);
        if (outside->tick <= view.recording->base_tick
            || outside->tick > view.recording->now_tick) {
            continue;
        }
        const TfSymbol *symbol = symbol_holding(view.info, view.recording, outside->address);
        Value *item = value_new_object(arena);
        protocol_set_unsigned(item, arena, "addr", outside->address);
        protocol_set_unsigned(item, arena, "size", outside->size);
        protocol_set_unsigned(item, arena, "tick", outside->tick);
        protocol_set_unsigned(item, arena, "since", outside->since);
        protocol_set_bool(item, arena, "since_start", outside->since_start);
        protocol_set_string_or_null(item, arena, "symbol",
                                    symbol != nullptr ? symbol->name : (Str){ 0 });
        value_array_push(list, item);
    }
    *result = value_new_object(arena);
    protocol_set(*result, "outside", list);
    return true;
}
