/*
 * timeflow/index.c — checkpoints of the recorded memory and marks of the runs, so the
 * questions of timeflow/replay start near their tick instead of at an end of the journal.
 *
 * The journal holds writes in tick order, and a run is put there when it ends, after the
 * writes its instructions made. A checkpoint is a record boundary: its memory has every
 * write before that record applied. For tick t the usable checkpoint is the last one whose
 * applied writes all come before t; the writes after it are applied up to the first one of
 * tick t or later.
 */
#include "timeflow/index.h"

#include <string.h>

#include "timeflow/replay.h"

void tf_index_free(TfIndex *index) {
    if (index->is_built) {
        arena_free(&index->arena);
    }
    memset(index, 0, sizeof *index);
}

static void remember_state(TfIndex *index, const TfRecording *recording) {
    index->recording = recording;
    index->journal = recording->journal;
    index->first = recording->first;
    index->end = recording->end;
    index->base_tick = recording->base_tick;
    index->now_tick = recording->now_tick;
    index->has_open = recording->has_open;
    index->open = recording->open;
}

bool tf_index_is_current(const TfIndex *index, const TfRecording *recording) {
    return index->is_built && index->recording == recording
           && index->journal == recording->journal && index->first == recording->first
           && index->end == recording->end && index->base_tick == recording->base_tick
           && index->now_tick == recording->now_tick && index->has_open == recording->has_open
           && (!recording->has_open
               || memcmp(&index->open, &recording->open, sizeof index->open) == 0);
}

/* Copies the part of a write that falls in [address, address + size) into `bytes`. */
static void apply_write(const TfRecording *recording, const TfWrite *write, uint64_t address,
                        size_t size, uint8_t *bytes) {
    uint64_t from = write->address > address ? write->address : address;
    uint64_t write_end = write->address + write->size;
    uint64_t to = write_end < address + size ? write_end : address + size;
    if (from < to) {
        tf_recording_read(recording, write->data + (from - write->address),
                          bytes + (from - address), (size_t)(to - from));
    }
}

static void add_checkpoint(TfIndex *index, const TfRecord *record, bool has_record,
                           bool has_write, uint64_t write_tick, const uint8_t *memory,
                           bool copy) {
    TfCheckpoint *checkpoint = vec_push(&index->checkpoints);
    *checkpoint = (TfCheckpoint){ .has_record = has_record, .has_write_before = has_write,
                                  .write_tick_before = write_tick, .memory = memory };
    if (has_record) {
        checkpoint->record = *record;
    }
    if (copy) {
        size_t size = index->recording->memory_size;
        uint8_t *snapshot = arena_alloc(&index->arena, size);
        memcpy(snapshot, memory, size);
        checkpoint->memory = snapshot;
    }
}

void tf_index_build_with(TfIndex *index, const TfRecording *recording, size_t spacing,
                         size_t run_stride) {
    tf_index_free(index);
    arena_init(&index->arena, 64 * 1024);
    index->is_built = true;
    remember_state(index, recording);
    vec_init(&index->checkpoints, &index->arena, sizeof(TfCheckpoint));
    vec_init(&index->run_marks, &index->arena, sizeof(TfRunMark));
    spacing = spacing > 0 ? spacing : 1;
    run_stride = run_stride > 0 ? run_stride : 1;

    TfRecord record;
    bool more = tf_recording_first(recording, &record);
    add_checkpoint(index, &record, more, false, 0, recording->base, false);
    if (!more) {
        return;
    }
    Arena scratch;
    arena_init(&scratch, 4096);
    uint8_t *memory = arena_alloc(&scratch, recording->memory_size);
    memcpy(memory, recording->base, recording->memory_size);
    uint64_t last_checkpoint = record.position;
    bool has_write = false;
    uint64_t write_tick = 0;
    uint64_t runs = 0;
    while (more) {
        if (record.position - last_checkpoint >= spacing) {
            add_checkpoint(index, &record, true, has_write, write_tick, memory, true);
            last_checkpoint = record.position;
        }
        if (record.kind == TF_RECORD_WRITE) {
            TfWrite write;
            tf_recording_write(recording, &record, &write);
            apply_write(recording, &write, recording->memory_start, recording->memory_size,
                        memory);
            has_write = true;
            write_tick = write.tick;
        } else {
            if (runs % run_stride == 0) {
                TfRun run;
                tf_recording_run(recording, &record, &run);
                *(TfRunMark *)vec_push(&index->run_marks) = (TfRunMark){ record, run.tick, runs };
            }
            runs += 1;
        }
        more = tf_recording_next(recording, &record);
    }
    arena_free(&scratch);
}

void tf_index_build(TfIndex *index, const TfRecording *recording) {
    size_t spacing = tf_recording_used(recording) / TF_INDEX_CHECKPOINTS + 1;
    tf_index_build_with(index, recording,
                        spacing > TF_INDEX_MIN_SPACING ? spacing : TF_INDEX_MIN_SPACING,
                        TF_INDEX_RUN_STRIDE);
}

/* ------------------------------------------------------------------ values */

/* The index of the last checkpoint whose applied writes all come before `tick`. */
static size_t checkpoint_for(const TfIndex *index, uint64_t tick) {
    size_t low = 0;
    size_t high = index->checkpoints.count;     /* checkpoint 0 always qualifies */
    while (high - low > 1) {
        size_t middle = low + (high - low) / 2;
        const TfCheckpoint *checkpoint = vec_at(&index->checkpoints, middle);
        if (!checkpoint->has_write_before || checkpoint->write_tick_before < tick) {
            low = middle;
        } else {
            high = middle;
        }
    }
    return low;
}

bool tf_index_memory(const TfIndex *index, uint64_t tick, uint64_t address, size_t size,
                     uint8_t *bytes) {
    const TfRecording *recording = index->recording;
    uint64_t memory_end = recording->memory_start + recording->memory_size;
    if (!tf_replay_covers(recording, tick) || address < recording->memory_start
        || address + size > memory_end) {
        return false;
    }
    const TfCheckpoint *checkpoint = vec_at(&index->checkpoints, checkpoint_for(index, tick));
    memcpy(bytes, checkpoint->memory + (address - recording->memory_start), size);
    TfRecord record = checkpoint->record;
    bool more = checkpoint->has_record;
    while (more) {
        if (record.kind == TF_RECORD_WRITE) {
            TfWrite write;
            tf_recording_write(recording, &record, &write);
            if (write.tick >= tick) {
                break;
            }
            apply_write(recording, &write, address, size, bytes);
        }
        more = tf_recording_next(recording, &record);
    }
    return true;
}

static bool overlaps(uint64_t start, uint64_t size, uint64_t other_start, uint64_t other_size) {
    return start < other_start + other_size && other_start < start + size;
}

bool tf_index_last_write(const TfIndex *index, uint64_t tick, uint64_t address, size_t size,
                         TfWrite *write) {
    const TfRecording *recording = index->recording;
    /* Every write of tick `tick` or later sits after the next checkpoint's start. */
    size_t next = checkpoint_for(index, tick) + 1;
    TfRecord record;
    bool more;
    if (next < index->checkpoints.count) {
        const TfCheckpoint *checkpoint = vec_at(&index->checkpoints, next);
        record = checkpoint->record;
        more = tf_recording_previous(recording, &record);
    } else {
        more = tf_recording_last(recording, &record);
    }
    while (more) {
        if (record.kind == TF_RECORD_WRITE) {
            tf_recording_write(recording, &record, write);
            if (write->tick < tick && overlaps(write->address, write->size, address, size)) {
                return true;
            }
        }
        more = tf_recording_previous(recording, &record);
    }
    return false;
}

/* ------------------------------------------------------------------ runs */

/* The record of the kept run that executes `tick` and how many kept runs come before it;
   false if none (it may be the open run). */
static bool run_record_at(const TfIndex *index, uint64_t tick, TfRecord *found, TfRun *run,
                          uint64_t *ordinal) {
    const Vec *marks = &index->run_marks;
    if (marks->count == 0 || ((const TfRunMark *)vec_at(marks, 0))->tick > tick) {
        return false;
    }
    size_t low = 0;
    size_t high = marks->count;
    while (high - low > 1) {
        size_t middle = low + (high - low) / 2;
        if (((const TfRunMark *)vec_at(marks, middle))->tick <= tick) {
            low = middle;
        } else {
            high = middle;
        }
    }
    const TfRunMark *mark = vec_at(marks, low);
    TfRecord record = mark->record;
    *ordinal = mark->ordinal;
    bool more = true;
    while (more) {
        if (record.kind == TF_RECORD_RUN) {
            tf_recording_run(index->recording, &record, run);
            if (run->tick > tick) {
                return false;
            }
            if (run->tick + run->count > tick) {
                *found = record;
                return true;
            }
            *ordinal += 1;
        }
        more = tf_recording_next(index->recording, &record);
    }
    return false;
}

static bool open_run_has(const TfRecording *recording, uint64_t tick) {
    return recording->has_open && recording->open.tick <= tick
           && tick < recording->open.tick + recording->open.count;
}

bool tf_index_run_at(const TfIndex *index, uint64_t tick, TfRun *run) {
    TfRecord record;
    uint64_t ordinal;
    if (run_record_at(index, tick, &record, run, &ordinal)) {
        return true;
    }
    if (open_run_has(index->recording, tick)) {
        *run = index->recording->open;
        return true;
    }
    return false;
}

bool tf_index_runs_near(const TfIndex *index, Arena *arena, uint64_t tick, size_t before,
                        size_t after, Vec *runs, size_t *current, uint64_t *ordinal) {
    const TfRecording *recording = index->recording;
    vec_init(runs, arena, sizeof(TfRun));
    *current = 0;
    TfRecord record;
    TfRun run;
    uint64_t kept_before = recording->run_count;
    bool is_kept = run_record_at(index, tick, &record, &run, &kept_before);
    if (!is_kept && !open_run_has(recording, tick)) {
        return false;
    }
    if (ordinal != nullptr) {
        *ordinal = is_kept ? kept_before : recording->run_count;
    }
    /* the runs before, newest first, from the record of the run (or the journal's end) */
    TfRun *earlier = arena_alloc(arena, sizeof *earlier * (before > 0 ? before : 1));
    size_t found = 0;
    TfRecord back = record;
    bool more = is_kept ? tf_recording_previous(recording, &back)
                        : tf_recording_last(recording, &back);
    while (more && found < before) {
        if (back.kind == TF_RECORD_RUN) {
            tf_recording_run(recording, &back, &earlier[found]);
            found += 1;
        }
        more = tf_recording_previous(recording, &back);
    }
    for (size_t i = found; i > 0; i--) {
        *(TfRun *)vec_push(runs) = earlier[i - 1];
    }
    *current = runs->count;
    if (!is_kept) {
        *(TfRun *)vec_push(runs) = recording->open;
        return true;
    }
    *(TfRun *)vec_push(runs) = run;
    size_t later = 0;
    more = tf_recording_next(recording, &record);
    while (more && later < after) {
        if (record.kind == TF_RECORD_RUN) {
            tf_recording_run(recording, &record, vec_push(runs));
            later += 1;
        }
        more = tf_recording_next(recording, &record);
    }
    if (later < after && recording->has_open) {
        *(TfRun *)vec_push(runs) = recording->open;
    }
    return true;
}

/* ------------------------------------------------------------------ changes */

bool tf_index_changes(const TfIndex *index, Arena *arena, uint64_t address, size_t size,
                      uint64_t from, uint64_t to, size_t limit, Vec *changes) {
    const TfRecording *recording = index->recording;
    vec_init(changes, arena, sizeof(TfChange));
    if (size == 0 || size > TF_VALUE_MAX) {
        return false;
    }
    if (from < recording->base_tick) {
        from = recording->base_tick;
    }
    uint8_t value[TF_VALUE_MAX];
    uint8_t before[TF_VALUE_MAX];
    if (!tf_index_memory(index, from, address, size, value)) {
        return false;
    }
    const TfCheckpoint *checkpoint = vec_at(&index->checkpoints, checkpoint_for(index, from));
    TfRecord record = checkpoint->record;
    bool more = checkpoint->has_record;
    bool in_tick = false;       /* a tick of [from, to) touched the range; `before` = before it */
    TfWrite last = { 0 };
    while (true) {
        TfWrite write;
        bool has_write = false;
        while (more && !has_write) {
            if (record.kind == TF_RECORD_WRITE) {
                tf_recording_write(recording, &record, &write);
                has_write = write.tick >= from
                            && overlaps(write.address, write.size, address, size);
            }
            more = tf_recording_next(recording, &record);
        }
        bool ends_tick = in_tick && (!has_write || write.tick != last.tick || write.tick >= to);
        if (ends_tick) {
            in_tick = false;
            if (memcmp(before, value, size) != 0) {
                if (limit > 0 && changes->count >= limit) {
                    return true;
                }
                uint8_t *bytes = arena_alloc(arena, size);
                memcpy(bytes, value, size);
                *(TfChange *)vec_push(changes) = (TfChange){ .tick = last.tick, .at = last.at,
                                                             .origin = last.origin,
                                                             .bytes = bytes };
            }
        }
        if (!has_write || write.tick >= to) {
            return false;
        }
        if (!in_tick) {
            memcpy(before, value, size);
            in_tick = true;
        }
        apply_write(recording, &write, address, size, value);
        last = write;
    }
}
