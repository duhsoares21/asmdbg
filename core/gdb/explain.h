/*
 * gdb/explain.h — explaining a crash: the instruction that failed, the probable cause,
 * where the bad value came from, and the DLLs.
 *
 * From the stop and the registers: the instruction at the faulting address and the address
 * it accessed. A movaps-like instruction with a misaligned address is a stack alignment
 * problem when the address is relative to rsp or rbp (the function was called with RSP off
 * 16), and the first .asm frame above it is the probable misaligned call. Otherwise a
 * near-null address is a null pointer and any other one an invalid pointer. The value
 * analysis tells where the base register got its value; the static findings on the call
 * chain are quoted; DLLs loaded from outside the system folders, or the same DLL from two
 * places, are listed, since a wrong DLL is a classic cause of crashes that happen only in one
 * environment.
 *
 * The text is Portuguese and ASCII, as the Python version writes it.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"
#include "gdb/session.h"

typedef struct {
    Str title;
    Vec lines;                  /* Str */
    Str instruction;            /* empty: unknown */
    bool has_address;
    uint64_t address;
    bool has_effective_address;
    uint64_t effective_address;
    Str cause;                  /* misaligned-sse, null-pointer, bad-pointer, unknown */
    Vec frames;                 /* GdbFrame */
    Vec related_findings;       /* const Finding * */
    Vec libraries;              /* Str */
} GdbExplanation;

/* Explains `stop` (normally a crash). Everything lives in `arena`. Fails when gdb does not
   answer the questions it needs (registers, the backtrace). */
[[nodiscard]] bool gdb_explain(GdbSession *session, Arena *arena, const GdbStop *stop,
                               GdbExplanation *explanation, Error *error);

/* The title and the lines, each line indented by two spaces, one per line. */
Str gdb_explanation_text(Arena *arena, const GdbExplanation *explanation);

/* Whether the instruction (gdb's text) is one that faults on an address not aligned to 16
   bytes (movaps, movdqa, fxsave...). */
bool gdb_needs_alignment16(Arena *arena, Str instruction);

/* The address [base + index*scale + displacement] of the first memory operand of an
   instruction in gdb's Intel syntax, from the registers (GdbRegister); false when there is
   no memory operand, it is rip-relative or uses an unknown register. */
bool gdb_effective_address(Str instruction, const Vec *registers, uint64_t *address);
