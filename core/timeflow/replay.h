/*
 * timeflow/replay.h — questions asked of a recording (timeflow/recording.h): the value of
 * any memory at any tick, the last write before a tick, the runs and writes of a stretch of
 * time, and every pass through an address.
 *
 * "At tick t" means just before the instruction of tick t runs: every write made by the
 * instructions before it is seen, none of its own. Ticks run from base_tick (the oldest
 * the ring still covers) to now_tick (the next instruction, the machine's present).
 *
 * Everything here only reads the recording, so it works the same on a live machine and,
 * later, on a recording read back from a file (phase FX1b).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/vec.h"
#include "timeflow/recording.h"

/* The most bytes one value question may ask for. */
constexpr size_t TF_VALUE_MAX = 4096;

/* Whether tick t can be answered: base_tick <= t <= now_tick. */
bool tf_replay_covers(const TfRecording *recording, uint64_t tick);

/* The `size` bytes at `address` as they were at `tick`. False when the tick is not covered,
   the range leaves the recorded memory or is larger than TF_VALUE_MAX. */
[[nodiscard]] bool tf_replay_value(const TfRecording *recording, uint64_t tick,
                                   uint64_t address, size_t size, uint8_t *bytes);

/* The newest write made before `tick` that touched [address, address + size). False when
   there is none in the recording (the bytes come from before it, or were never written). */
[[nodiscard]] bool tf_replay_last_write(const TfRecording *recording, uint64_t tick,
                                        uint64_t address, size_t size, TfWrite *write);

/* The runs that executed something in [from, to), oldest first, the open one included, at
   most `limit` (0 = no limit) into `runs` (TfRun, allocated from `arena`). Returns whether
   more were left out. */
bool tf_replay_runs(const TfRecording *recording, Arena *arena, uint64_t from, uint64_t to,
                    size_t limit, Vec *runs);

/* The writes made by the instructions of [from, to), oldest first, as `tf_replay_runs`. */
bool tf_replay_writes(const TfRecording *recording, Arena *arena, uint64_t from, uint64_t to,
                      size_t limit, Vec *writes);

/* Where `address` sits in a run: its instruction index (0 = the run's start), or -1 if no
   instruction of the run starts there. Only the machine can tell (it decodes the code), so
   the caller gives it. */
typedef int64_t (*TfIndexInRun)(void *context, const TfRun *run, uint64_t address);

/* The tick of every execution of the instruction at `address`, oldest first, into `ticks`
   (uint64_t, from `arena`). These are the frames when `address` is the frame marker. */
void tf_replay_passes(const TfRecording *recording, Arena *arena, uint64_t address,
                      TfIndexInRun index_in_run, void *context, Vec *ticks);
