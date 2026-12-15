/*
 * dos/program.h — the source map of a DOS program, built from its NASM units.
 *
 * dos/srcmap knows how to read a listing and lay sections out; which listing lines are
 * instructions, and where a label without a computed offset lands, needs the NASM front end
 * (nasm/). This module joins the two:
 *
 *   1. each unit goes through the front end (nasm -E, parser, symbol table);
 *   2. its preprocessed text is assembled again with a listing (-l): line k of the listing is
 *      line k of that text, so each listed offset belongs to one statement, and through it to
 *      a line of the original source;
 *   3. the statements that are instructions and emit bytes become the map's lines;
 *   4. the sections are laid out as the build does: a .COM (-f bin) from a `[map all]` added
 *      at the end of the text, an .EXE (-f obj) by linking the objects with dos/omf.
 *
 * A .COM is assembled from its first unit only, as the build does; an .EXE from every unit,
 * linked in their order.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "dos/srcmap.h"
#include "nasm/symbols.h"
#include "nasm/unit.h"

typedef struct {
    NasmSourceMap map;
    NasmSymbolTable *tables;            /* one per unit used */
    size_t table_count;
    uint16_t load_segment;              /* .COM: the PSP segment; .EXE: the image's */
} DosProgram;

/* Builds the map of a .COM (`is_exe` false) or an .EXE from `units`. Everything lives in
   `arena`. Fails when a unit cannot be read or assembled (the message has nasm's own) or,
   for an .EXE, when the objects do not link. */
[[nodiscard]] bool dos_program_load(Arena *arena, const NasmUnit *units, size_t unit_count,
                                    bool is_exe, DosProgram *program, Error *error);

/* The byte size of a symbol (name trimmed), for a watchpoint without a size: the first unit
   whose table knows it with a size. 0 when unknown. Fits DosSession's symbol_size, with the
   DosProgram as context. */
uint64_t dos_program_symbol_size(void *program, Str name);
