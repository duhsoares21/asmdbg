/*
 * gdb/aligncheck.h — checking stack alignment while the program runs, and watchpoints with
 * the size of a symbol.
 *
 * The checker sets breakpoints that do not stop the user (the program goes on by itself):
 *   - at the entry of each asm function: RSP must be 8 mod 16 (the call just pushed the
 *     return address);
 *   - at each call to an external or indirect target: RSP must be 0 mod 16.
 * Each point is disabled after its first violation or after a few correct passes, which
 * samples every place without stopping hot loops again and again.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"
#include "gdb/session.h"

typedef enum : uint8_t {
    GDB_PROBE_ENTRY,
    GDB_PROBE_CALL,
} GdbProbeKind;

typedef struct {
    GdbProbeKind kind;
    uint64_t address;
    size_t unit;
    size_t statement;
    Str function;
    Str target;                 /* calls: the callee, or "(indireto)" */
    int hits;
    Str breakpoint;
} GdbProbe;

typedef struct {
    GdbProbeKind kind;
    Str file;                   /* relative to the project root, with '/' */
    int line;
    Str function;
    uint64_t rsp;
    Str target;
    Vec chain;                  /* Str: the functions of the stack, innermost first */
} GdbViolation;

typedef struct {
    GdbSession *session;
    int max_good_hits;
    Vec probes;                 /* GdbProbe */
    Vec violations;             /* GdbViolation */
    int hits;
} GdbAlignmentChecker;

/* Prepares a checker; it needs the session's .asm map (a project). Things it keeps live in
   `arena`. */
[[nodiscard]] bool gdb_align_init(GdbAlignmentChecker *checker, GdbSession *session,
                                  Arena *arena, int max_good_hits, Error *error);

/* Starts the program, sets the probes and lets it run, checking at each probe, until it
   stops for another reason (exit, crash, a user breakpoint). */
[[nodiscard]] bool gdb_align_run(GdbAlignmentChecker *checker, Arena *arena, double timeout,
                                 GdbStop *stop, Error *error);

/* One line per violation and the summary line. */
Str gdb_align_report(Arena *arena, const GdbAlignmentChecker *checker);

/* "file:line: alinhamento em runtime: ..." with the stack below it. */
Str gdb_violation_text(Arena *arena, const GdbViolation *violation);

/* A hardware watchpoint on a symbol, or on a field of a struc at that symbol, with the
   width of the symbol (or field) and float or double when its data is floating point. The
   expression set goes to `expression`. Needs the project. */
[[nodiscard]] bool gdb_watch_symbol(GdbSession *session, Arena *arena, Str name, Str field,
                                    Str kind, Str *number, Str *expression, Error *error);
