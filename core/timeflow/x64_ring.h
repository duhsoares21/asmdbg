/*
 * timeflow/x64_ring.h — reading the recording of an instrumented x86-64 program (phase FX3a):
 * the program's map (its .tfmap section and symbols, read from the executable file) and the
 * shared memory the runtime writes (timeflow/x64_layout.h), turned into a TfRecording that
 * every TimeFlow question already knows how to answer.
 *
 * Ticks: tick n is the n-th instruction of the project's code (the instrumented units) the
 * main thread ran since the program started; code outside the project (DLLs, the CRT) does
 * not count. A block record stands for all the instructions of its block, and the n-th write
 * record after it belongs to the n-th instruction of the block that records writes.
 *
 * The shared memory is only read while the program waits at the frame marker (a cooperative
 * pause) or after it ended: then the runtime is not writing, and the published position is
 * exact.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/shared_memory.h"
#include "base/str.h"
#include "base/vec.h"
#include "timeflow/recording.h"
#include "timeflow/tflow.h"
#include "timeflow/x64_layout.h"

typedef struct {
    uint32_t rva;
    uint32_t file;              /* index in TfxMap.files */
    int32_t line;
    uint32_t flags;             /* TFX_INSTRUCTION_* */
    uint32_t size;              /* bytes up to the next instruction of its unit (with the
                                   instrumentation after it); 1 for the last */
} TfxInstruction;

typedef struct {
    uint32_t rva;
    uint32_t first;             /* index in TfxMap.instructions */
    uint32_t count;
} TfxBlock;

/* A named address of the executable. Static names of different objects may repeat (two
   units with their own `counter`): tfx_map_load gives each of them the name `name@unit`,
   with the unit's source file name without extension (tfx_unit_name). */
typedef struct {
    Str name;
    uint32_t rva;
    uint32_t size;              /* up to the next symbol of its section */
    uint32_t object;            /* which object file of the link it comes from */
} TfxSymbol;

typedef struct {
    Str program;                /* the executable, absolute */
    Vec files;                  /* Str: sources named by the map */
    Vec instructions;           /* TfxInstruction, unit by unit, in each unit's order */
    Vec blocks;                 /* TfxBlock, by RVA */
    Vec symbols;                /* TfxSymbol of the writable sections, by RVA */
    Vec code_symbols;           /* TfxSymbol: labels of the project's code, by RVA */
    Map imports;                /* function name -> Str *: the DLL it is imported from */
    size_t unseen;              /* instructions whose writes the journal does not see */
} TfxMap;

/* Reads the map of the instrumented executable at `program`. Fails when it is not a PE
   file or has no .tfmap section (it was not built for TimeFlow). */
[[nodiscard]] bool tfx_map_load(Arena *arena, Str program, TfxMap *map, Error *error);

/* The DLL the program imports `name` from (a leading __imp_ is ignored); empty if none. */
Str tfx_map_import_library(const TfxMap *map, Str name);

/* The block whose first instruction is at `rva`, or nullptr. */
const TfxBlock *tfx_map_block(const TfxMap *map, uint32_t rva);

/* The name a symbol repeated in several units gets in the unit whose source is `source`:
   "counter@game" for counter of src/game.asm. */
Str tfx_unit_name(Arena *arena, Str name, Str source);

typedef struct {
    SharedMemory memory;
    TfxHeader *header;
} TfxRing;

/* The name of the shared memory of the program with this process id. */
Str tfx_ring_name(Arena *arena, uint32_t process_id);

/* Opens the shared memory `name` once the runtime has filled its header. False while it is
   not there yet (the caller retries) or when the runtime reported an error. */
[[nodiscard]] bool tfx_ring_open(Str name, TfxRing *ring, Error *error);
void tfx_ring_close(TfxRing *ring);

/* The frame an image of the window that arrived at `counter` (clock_counter) shows, or the
   one after it: the last frame the program had painted by then or, in a program whose
   painting calls the instrumenter does not know, the last one that had begun. 0 before the
   first. Measured in docs/timeflow/MEDICAO6.md: within one frame. */
uint64_t tfx_frame_painted_by(const TfxHeader *header, uint64_t counter);

typedef struct {
    uint64_t blocks;            /* block records read */
    uint64_t writes;            /* write and fill records */
    uint64_t unknown_blocks;    /* block records the map does not know (should be 0) */
    uint64_t orphan_writes;     /* writes before the first block (of a block already
                                   dropped): applied to the base */
    uint64_t gaps;              /* chunks whose tick did not follow the previous (should
                                   be 0) */
} TfxReadStats;

/* Turns what the ring holds into `recording` (initialized here with a journal of
   `journal_size` bytes; free it with tf_recording_free). The program must be paused or
   ended. */
[[nodiscard]] bool tfx_ring_read(const TfxRing *ring, const TfxMap *map, size_t journal_size,
                                 TfRecording *recording, TfxReadStats *stats, Error *error);

/* Memory found different from the recording at the pause of tick `tick` (phase FX4b2): the
   real bytes, put back into the journal as a TF_ORIGIN_OUTSIDE write seen from that tick. */
typedef struct {
    uint64_t tick;
    uint64_t address;
    uint32_t size;
    const uint8_t *bytes;
} TfxOutside;

/* tfx_ring_read that also puts `outside` (`count` of them, by tick) into the journal where
   their ticks fall; those at or before the ring's base tick are left out (the caller puts
   them into the base). */
[[nodiscard]] bool tfx_ring_read_with(const TfxRing *ring, const TfxMap *map,
                                      size_t journal_size, const TfxOutside *outside,
                                      size_t count, TfRecording *recording,
                                      TfxReadStats *stats, Error *error);

/* Fills `info` (initialized by the caller) with what the map knows: the sources as they are
   on disk now, the lines of every instruction, the symbols. Addresses are those of the run
   whose image was loaded at `image_base`. */
void tfx_build_info(const TfxMap *map, uint64_t image_base, TfInfo *info);
