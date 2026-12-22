/*
 * timeflow/replay.c — answers from a recording by walking its journal.
 *
 * A value is rebuilt backwards: from the newest write before the tick towards the oldest,
 * each byte takes the first write that covers it, and bytes no kept write covers come from
 * the base. That stops as soon as every byte is known, so recent values are cheap however
 * long the recording is. Writes are in the journal in tick order; runs are put there when
 * they end, so their ticks are in order among themselves too.
 */
#include "timeflow/replay.h"

#include <string.h>

bool tf_replay_covers(const TfRecording *recording, uint64_t tick) {
    return tick >= recording->base_tick && tick <= recording->now_tick;
}

static bool overlaps(uint64_t start, uint64_t size, uint64_t other_start, uint64_t other_size) {
    return start < other_start + other_size && other_start < start + size;
}

bool tf_replay_value(const TfRecording *recording, uint64_t tick, uint64_t address,
                     size_t size, uint8_t *bytes) {
    uint64_t memory_end = recording->memory_start + recording->memory_size;
    if (!tf_replay_covers(recording, tick) || size > TF_VALUE_MAX
        || address < recording->memory_start || address + size > memory_end) {
        return false;
    }
    bool known[TF_VALUE_MAX];
    memset(known, 0, size);
    size_t missing = size;

    TfRecord record;
    bool more = tf_recording_last(recording, &record);
    while (more && missing > 0) {
        if (record.kind == TF_RECORD_WRITE) {
            TfWrite write;
            tf_recording_write(recording, &record, &write);
            if (write.tick < tick && overlaps(write.address, write.size, address, size)) {
                uint64_t from = write.address > address ? write.address : address;
                uint64_t to = write.address + write.size < address + size
                                  ? write.address + write.size : address + size;
                for (uint64_t at = from; at < to; at++) {
                    size_t index = (size_t)(at - address);
                    if (!known[index]) {
                        tf_recording_read(recording, write.data + (at - write.address),
                                          &bytes[index], 1);
                        known[index] = true;
                        missing -= 1;
                    }
                }
            }
        }
        more = tf_recording_previous(recording, &record);
    }
    for (size_t i = 0; i < size && missing > 0; i++) {
        if (!known[i]) {
            bytes[i] = recording->base[address + i - recording->memory_start];
        }
    }
    return true;
}

bool tf_replay_last_write(const TfRecording *recording, uint64_t tick, uint64_t address,
                          size_t size, TfWrite *write) {
    TfRecord record;
    bool more = tf_recording_last(recording, &record);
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

/* Whether a vector bounded by `limit` (0 = none) has room for one more. */
static bool has_room(const Vec *items, size_t limit) {
    return limit == 0 || items->count < limit;
}

bool tf_replay_runs(const TfRecording *recording, Arena *arena, uint64_t from, uint64_t to,
                    size_t limit, Vec *runs) {
    vec_init(runs, arena, sizeof(TfRun));
    TfRecord record;
    bool more = tf_recording_first(recording, &record);
    while (more) {
        if (record.kind == TF_RECORD_RUN) {
            TfRun run;
            tf_recording_run(recording, &record, &run);
            if (run.tick >= to) {
                return false;
            }
            if (run.tick + run.count > from) {
                if (!has_room(runs, limit)) {
                    return true;
                }
                *(TfRun *)vec_push(runs) = run;
            }
        }
        more = tf_recording_next(recording, &record);
    }
    const TfRun *open = &recording->open;
    if (recording->has_open && open->tick < to && open->tick + open->count > from) {
        if (!has_room(runs, limit)) {
            return true;
        }
        *(TfRun *)vec_push(runs) = *open;
    }
    return false;
}

bool tf_replay_writes(const TfRecording *recording, Arena *arena, uint64_t from, uint64_t to,
                      size_t limit, Vec *writes) {
    vec_init(writes, arena, sizeof(TfWrite));
    TfRecord record;
    bool more = tf_recording_first(recording, &record);
    while (more) {
        if (record.kind == TF_RECORD_WRITE) {
            TfWrite write;
            tf_recording_write(recording, &record, &write);
            if (write.tick >= to) {
                return false;
            }
            if (write.tick >= from) {
                if (!has_room(writes, limit)) {
                    return true;
                }
                *(TfWrite *)vec_push(writes) = write;
            }
        }
        more = tf_recording_next(recording, &record);
    }
    return false;
}

static void add_pass(const TfRun *run, uint64_t address, TfIndexInRun index_in_run,
                     void *context, Vec *ticks) {
    if (address < run->start || address > run->last) {
        return;
    }
    int64_t index = index_in_run(context, run, address);
    if (index >= 0 && (uint64_t)index < run->count) {
        *(uint64_t *)vec_push(ticks) = run->tick + (uint64_t)index;
    }
}

void tf_replay_passes(const TfRecording *recording, Arena *arena, uint64_t address,
                      TfIndexInRun index_in_run, void *context, Vec *ticks) {
    vec_init(ticks, arena, sizeof(uint64_t));
    TfRecord record;
    bool more = tf_recording_first(recording, &record);
    while (more) {
        if (record.kind == TF_RECORD_RUN) {
            TfRun run;
            tf_recording_run(recording, &record, &run);
            add_pass(&run, address, index_in_run, context, ticks);
        }
        more = tf_recording_next(recording, &record);
    }
    if (recording->has_open) {
        add_pass(&recording->open, address, index_in_run, context, ticks);
    }
}
