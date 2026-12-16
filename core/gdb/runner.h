/*
 * gdb/runner.h — `asmdbg-core run`: runs a program under gdb and explains its crash.
 *
 * The program runs to the end (or with the alignment checker, which stops at its probes and
 * goes on); what it printed comes first, then the crash explanation, or how it ended. With
 * the project's asmdbg.toml the .asm lines, the full backtrace and the static findings are
 * part of the explanation.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

/* The exit code of a run whose program crashed. */
constexpr int GDB_RUN_CRASHED = 3;

typedef struct {
    Str config;                 /* asmdbg.toml; empty: the one in the current folder, if any */
    Str root;                   /* empty: the folder of the config */
    Str gdb;                    /* empty: gdb_find decides */
    bool check_alignment;
    Str program;
    Vec arguments;              /* Str */
} GdbRunOptions;

/* Runs the program. The report goes to `output`, problems that stop the run to
   `problem`. Returns the exit code: 0 (the program exited or stopped), GDB_RUN_CRASHED, or
   2 (the run could not happen). */
int gdb_run(Arena *arena, const GdbRunOptions *options, Str *output, Str *problem);
