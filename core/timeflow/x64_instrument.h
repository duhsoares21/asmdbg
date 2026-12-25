/*
 * timeflow/x64_instrument.h — the instrumentation of an x86-64 NASM unit for a TimeFlow
 * recording (phase FX3a).
 *
 * Input: the lines of `nasm -E` of one unit (nasm/preprocess). Output: the same program as
 * NASM text, with code added that writes records into the recording (the layout and the
 * records are in timeflow/x64_layout.h), and a .tfmap section describing every original
 * instruction (its address, source line and what records it makes).
 *
 *   - a block record before the first instruction of each basic block: after a label that
 *     code jumps to, after a conditional jump, loop or call (where execution comes back),
 *     after an unconditional jump or return, at the start of a code section;
 *   - a write record after every instruction that stores to memory that is not the stack
 *     (base or index rsp/rbp), with the address and the new bytes read back from memory, so
 *     read-modify-write instructions (inc, add...) record their result;
 *   - a fill record before `stos` / `rep stos` (destination, count and value);
 *   - a call to the runtime's __tf_frame before the frame marker's instruction;
 *   - a call to its __tf_painted after each call that shows a frame or paints the window
 *     (nasm/shows_frame.h), in the units of the project (phase FX6b).
 *
 * No register is reserved and the flags are never touched: the added code saves the two
 * registers it needs in TEB slots (mov to gs:, no push, so code that keeps data below rsp
 * stays intact), uses only mov and lea, and picks registers the instruction's address does
 * not use. Writes the journal does not see are marked in the map as UNSEEN (string copies,
 * atomics, fs:/gs: addresses, wider than 32 bytes, instructions it does not know): the
 * TimeFlow shows them as "escrita fora do codigo do projeto".
 *
 * Every added line is attributed (with %line) to the instruction it belongs to, and the
 * original lines keep their own place, so the debug information still names the sources.
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    Str frame_file;             /* the frame marker's source (absolute); empty: none */
    int frame_line;
} TfxOptions;

typedef struct {
    size_t instructions;        /* original instructions in code sections */
    size_t blocks;
    size_t writes;              /* write records added */
    size_t fills;
    size_t stack;               /* stores to the stack, not recorded */
    size_t unseen;              /* stores the journal does not see */
    size_t frames;              /* frame marker calls added (0 or 1 per unit) */
    size_t paints;              /* painting calls whose return is noted */
} TfxStats;

/* The instrumented text of `lines` (NasmLine). Never fails: what it cannot instrument it
   leaves as it was and counts as unseen. */
Str tfx_instrument(Arena *arena, const Vec *lines, const TfxOptions *options, TfxStats *stats);
