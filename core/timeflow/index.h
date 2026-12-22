/*
 * timeflow/index.h — an index over a recording that is no longer growing, so the TimeFlow
 * window can move through it fast: the memory at any tick, the run that executes a tick and
 * the runs around it, the last write before a tick and every change of a value.
 *
 * Answers are exactly those of timeflow/replay (the tests compare them); only the cost
 * changes. replay walks the whole journal for an old tick (measured: the 64000 pixels of a
 * mode 13h screen at the oldest tick of a full 64 MB ring took 1.1 s); the index keeps
 *
 *     checkpoints  copies of the recorded memory at record boundaries, at most
 *                  TF_INDEX_CHECKPOINTS, evenly spaced in the journal: a value at tick t is
 *                  the nearest copy before t plus the writes from there up to t
 *     run marks    the position of every TF_INDEX_RUN_STRIDE-th run, to find the run of a
 *                  tick without walking from the oldest record
 *
 * Building walks the journal once. The index belongs to one state of one recording:
 * tf_index_is_current says whether the recording changed since (a live recording that grew,
 * another file opened at the same place), and then it must be built again.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/vec.h"
#include "timeflow/recording.h"

constexpr size_t TF_INDEX_CHECKPOINTS = 64;
constexpr size_t TF_INDEX_MIN_SPACING = 256 * 1024;   /* journal bytes between checkpoints */
constexpr size_t TF_INDEX_RUN_STRIDE = 256;

typedef struct {
    bool has_record;            /* false: the checkpoint is at the end of the journal */
    TfRecord record;            /* the first record not applied to `memory` */
    bool has_write_before;
    uint64_t write_tick_before; /* tick of the last write applied */
    const uint8_t *memory;      /* the recorded memory with every write before `record` */
} TfCheckpoint;

typedef struct {
    TfRecord record;
    uint64_t tick;              /* of the run in that record */
    uint64_t ordinal;           /* how many kept runs come before it */
} TfRunMark;

typedef struct {
    Arena arena;
    bool is_built;
    /* the state of the recording it was built for */
    const TfRecording *recording;
    const uint8_t *journal;
    uint64_t first;
    uint64_t end;
    uint64_t base_tick;
    uint64_t now_tick;
    bool has_open;
    TfRun open;
    Vec checkpoints;            /* TfCheckpoint, in journal order */
    Vec run_marks;              /* TfRunMark, in journal order */
} TfIndex;

/* A change of the value of a range: the instruction of `tick` made the bytes `bytes`
   (`size` of them, the whole range as it was right after that instruction). */
typedef struct {
    uint64_t tick;
    uint64_t at;
    TfOrigin origin;
    const uint8_t *bytes;
} TfChange;

/* Builds the index of `recording` as it is now (an index built before is freed first). */
void tf_index_build(TfIndex *index, const TfRecording *recording);
void tf_index_free(TfIndex *index);

/* tf_index_build with a chosen checkpoint spacing (journal bytes) and run stride, so tests
   can index small recordings densely. */
void tf_index_build_with(TfIndex *index, const TfRecording *recording, size_t spacing,
                         size_t run_stride);

/* Whether the index was built for `recording` in its present state. */
bool tf_index_is_current(const TfIndex *index, const TfRecording *recording);

/* tf_replay_value without its TF_VALUE_MAX limit: `size` bytes at `address` at `tick`. */
[[nodiscard]] bool tf_index_memory(const TfIndex *index, uint64_t tick, uint64_t address,
                                   size_t size, uint8_t *bytes);

/* tf_replay_last_write, walking back only from the writes near `tick`. */
[[nodiscard]] bool tf_index_last_write(const TfIndex *index, uint64_t tick, uint64_t address,
                                       size_t size, TfWrite *write);

/* The run that executes `tick` (the open run included). False when no kept run has it. */
[[nodiscard]] bool tf_index_run_at(const TfIndex *index, uint64_t tick, TfRun *run);

/* The run of `tick` with up to `before` runs before it and `after` runs after it, oldest
   first, into `runs` (TfRun, from `arena`); `*current` = the index of the run of `tick` in
   `runs`, and `*ordinal` (if not null) = how many runs the recording keeps before it.
   False (and no runs) when no run has `tick`. */
bool tf_index_runs_near(const TfIndex *index, Arena *arena, uint64_t tick, size_t before,
                        size_t after, Vec *runs, size_t *current, uint64_t *ordinal);

/* The changes of [address, address + size) made by the instructions of [from, to), oldest
   first, at most `limit` (0 = no limit), into `changes` (TfChange, bytes from `arena`); an
   instruction that wrote the same bytes again is not a change. Returns whether more were
   left out. `size` is at most TF_VALUE_MAX. */
bool tf_index_changes(const TfIndex *index, Arena *arena, uint64_t address, size_t size,
                      uint64_t from, uint64_t to, size_t limit, Vec *changes);
