/*
 * nasm/preprocess.h — `nasm -E` with the unit's flags, and each output line traced back to
 * the original source.
 *
 * NASM writes markers into the preprocessed text:
 *
 *     %line N+M file
 *
 * meaning: the next line came from line N of `file`, and each following line advances by M
 * (M = 0: a macro expansion, all of whose lines belong to the same source line). Directive
 * lines and lines of false %if branches disappear; NASM writes a new marker where it resumes.
 *
 * A quirk of NASM 3: the expansion of a multi-line macro defined with %macro is marked with
 * the line of the macro's DEFINITION (say, SDL_structs.inc:9), not of the call. Findings must
 * point at the call, so every line keeps two places:
 *   position = where the text came from (what the marker says);
 *   site     = where to report it (for a %macro body: the line that called the macro).
 * Everything the analysis reports uses `site`, always in the original sources, never in the
 * `nasm -E` text.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"
#include "nasm/directives.h"
#include "nasm/unit.h"

typedef struct {
    Str text;                   /* the line of `nasm -E` */
    NasmPosition position;      /* where the text came from */
    NasmPosition site;          /* where to report findings about it */
    bool is_expansion;          /* came from a macro expansion */
} NasmLine;

/* An %if branch the scan evaluated one way and `nasm -E` the other. */
typedef struct {
    Str file;
    int line;                   /* the directive that opens the branch */
    bool predicted;
    bool observed;
} NasmConflict;

typedef struct {
    const NasmUnit *unit;
    Vec lines;                  /* NasmLine, one per line of the `nasm -E` text */
    NasmDirectiveScan scan;     /* with every branch's activity settled where possible */
    Str standard_error;         /* NASM's warnings */
    Vec conflicts;              /* NasmConflict */
} NasmPreprocessed;

/* Scans the directives, runs `nasm -E` and traces its lines. Fails when a source cannot be
   read, nasm cannot start, or nasm reports an error (its message is in `error`). */
[[nodiscard]] bool nasm_preprocess(Arena *arena, const NasmUnit *unit,
                                   NasmPreprocessed *result, Error *error);

/* The lines of `nasm -E` output with their origin and site. `source` is the unit's source
   (where text before the first marker comes from) and relative marker names start at `cwd`.
   The scan says which lines are macro bodies and which lines call macros. */
Vec nasm_trace_lines(Arena *arena, Str text, Str source, Str cwd,
                     const NasmDirectiveScan *scan);                    /* NasmLine */

/* Settles every %if branch from what `nasm -E` emitted: a branch the scan could not
   evaluate takes the observed value, and one it got wrong becomes a conflict. */
void nasm_reconcile(Arena *arena, NasmPreprocessed *result);
