/*
 * timeflow/recording.h — a TimeFlow recording: what a program executed and wrote, kept in a
 * ring of fixed size so it reaches back as far as memory allows.
 *
 * Time is counted in ticks: tick n is the n-th instruction executed since the recording
 * started (0 = the first). Two streams share one circular journal:
 *
 *     runs    straight pieces of code: the instruction at `start` and the `count - 1` that
 *             followed it without a jump, from tick `tick` on (a basic block as executed)
 *     writes  every memory write with its NEW bytes, the instruction that made it (its tick
 *             and address) and who made it (the program, the system on its behalf, the
 *             debugger)
 *
 * Next to the journal the recording keeps `base`: the memory as it was at `base_tick`. When
 * the journal is full the oldest records are dropped, and a dropped write is applied to the
 * base first, so the value of any byte at any tick from `base_tick` on is the base plus the
 * kept writes made before that tick (timeflow/replay does that). The run in progress is not
 * in the journal yet: it is `open` until the next jump ends it.
 *
 * The recording knows nothing about the machine: dos/flow feeds it for the DOS emulator, and
 * the x86-64 instrumentation will feed it from its own ring (phase FX3a). Addresses are the
 * machine's (linear on DOS); `segment` is the code segment of a run on DOS and 0 elsewhere.
 *
 * Each record is stored as [kind][payload size, 4 bytes][payload][payload size, 4 bytes], so
 * it can be walked forwards and backwards, like the DOS undo history (dos/history.h).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"

typedef enum : uint8_t {
    TF_RECORD_RUN = 1,
    TF_RECORD_WRITE = 2,
} TfRecordKind;

typedef enum : uint8_t {
    TF_ORIGIN_PROGRAM,      /* an instruction of the program */
    TF_ORIGIN_SYSTEM,       /* the BIOS/DOS (or a library) on behalf of the instruction at
                               `at`, or an interrupt delivered after it */
    TF_ORIGIN_DEBUGGER,     /* the user, through the debugger, after the instruction at `at` */
    TF_ORIGIN_OUTSIDE,      /* found at a live pause: the memory differed from the recording,
                               so something outside the recorded code (a DLL, the CRT, another
                               thread, an instruction the journal does not see) wrote it
                               before; `at` is 0 and the value is exact from the pause on */
} TfOrigin;

typedef struct {
    uint64_t tick;          /* of its first instruction */
    uint32_t count;         /* instructions in it */
    uint32_t segment;
    uint64_t start;         /* address of the first instruction */
    uint64_t last;          /* address of the last one */
} TfRun;

typedef struct {
    uint64_t tick;          /* the instruction that wrote (the value is seen from tick + 1) */
    uint64_t at;            /* its address */
    uint64_t address;
    uint32_t size;
    TfOrigin origin;
    uint64_t data;          /* position of the new bytes in the journal (tf_recording_read) */
} TfWrite;

typedef struct {
    Arena arena;
    uint64_t memory_start;  /* the memory the base covers */
    size_t memory_size;
    uint8_t *base;          /* the memory at base_tick */
    uint64_t base_tick;     /* the first tick whose values can be rebuilt */
    uint64_t now_tick;      /* the tick of the next instruction */

    uint8_t *journal;       /* journal_size bytes, a power of two */
    size_t journal_size;
    uint64_t first;         /* position of the oldest record (positions never wrap) */
    uint64_t end;           /* position after the newest record */
    uint64_t run_count;     /* records kept */
    uint64_t write_count;
    uint64_t dropped_runs;
    uint64_t dropped_writes;

    bool has_open;
    TfRun open;             /* the run in progress */
} TfRecording;

/* A record found while walking the journal. */
typedef struct {
    uint64_t position;
    TfRecordKind kind;
    uint32_t size;          /* payload size */
} TfRecord;

/* Smallest journal accepted; smaller sizes are raised to it. */
constexpr size_t TF_JOURNAL_MIN = 64 * 1024;

/* Starts a recording at tick 0 with a copy of `memory_size` bytes of `memory` (the machine's
   memory from address `memory_start`; nullptr = a zeroed base the caller fills in, as a
   recording read back from a file). `journal_size` is rounded up to a power of two. */
void tf_recording_init(TfRecording *recording, uint64_t memory_start, const uint8_t *memory,
                       size_t memory_size, size_t journal_size);
void tf_recording_free(TfRecording *recording);

/* One instruction executed at `address` (tick now_tick): it extends the open run when
   `continues_run` (it came right after the run's last instruction, without a jump), or ends
   that run and opens a new one. Returns its tick. */
uint64_t tf_recording_instruction(TfRecording *recording, uint32_t segment, uint64_t address,
                                  bool continues_run);

/* A whole run at once: `count` instructions from `start` to `last` (a basic block of a
   machine that records blocks, not instructions: the x86-64 instrumentation). The open run
   is closed and this one is left open, so the writes its instructions made can follow it.
   Returns the tick of its first instruction. */
uint64_t tf_recording_open_run(TfRecording *recording, uint32_t segment, uint64_t start,
                               uint64_t last, uint32_t count);

/* Puts the open run in the journal (the recording is stopping). */
void tf_recording_close_run(TfRecording *recording);

/* A write of `size` new bytes by the instruction of `tick` (at most now_tick). Writes larger
   than a quarter of the journal are stored in pieces. */
void tf_recording_add_write(TfRecording *recording, uint64_t tick, uint64_t at,
                            uint64_t address, TfOrigin origin, const uint8_t *bytes,
                            size_t size);

/* A change made before the first instruction: it goes straight into the base. */
void tf_recording_patch_base(TfRecording *recording, uint64_t address, const uint8_t *bytes,
                             size_t size);

/* Walking the journal, oldest to newest or back. Each returns false when there is no such
   record. */
bool tf_recording_first(const TfRecording *recording, TfRecord *record);
bool tf_recording_next(const TfRecording *recording, TfRecord *record);
bool tf_recording_last(const TfRecording *recording, TfRecord *record);
bool tf_recording_previous(const TfRecording *recording, TfRecord *record);

/* The record's contents; the record must be of that kind. */
void tf_recording_run(const TfRecording *recording, const TfRecord *record, TfRun *run);
void tf_recording_write(const TfRecording *recording, const TfRecord *record, TfWrite *write);

/* Copies `size` bytes of the journal from `position` (TfWrite.data). */
void tf_recording_read(const TfRecording *recording, uint64_t position, void *buffer,
                       size_t size);

/* Journal bytes in use. */
size_t tf_recording_used(const TfRecording *recording);
