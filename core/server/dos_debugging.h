/*
 * server/dos_debugging.h — what only the DOS debugger has: its session opened on the
 * project's program, its stops, state and explanation in the protocol's shape, the screen
 * and keyboard of the emulated PC, its speed, going back in time, and running a DOS program
 * without the debugger.
 *
 * The commands shared with gdb (run, step, breakpoints...) are in server/debugging, which
 * calls the functions here when the session is a DOS one.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/value.h"
#include "dos/session.h"
#include "server/server.h"

/* Opens the DOS session on the project's program (not started), with the source map and
   the watchpoints and interrupt breaks the server keeps. Worker thread. */
[[nodiscard]] bool dos_debugging_open_session(Server *server, Arena *arena, Error *error);

/* The stop as the protocol sends it: reason, signal, meaning, exited, crashed, exit_code,
   and watch, intbreak and reverse when the stop has them. */
Value *dos_debugging_stop(Arena *arena, const DosStop *stop);

/* The state of the stopped program (registers, CS:IP, frames, disassembly, stack words). */
[[nodiscard]] bool dos_debugging_state(Server *server, Arena *arena, Value **state,
                                       Error *error);

[[nodiscard]] bool dos_debugging_explain(Server *server, Arena *arena, Value **explanation,
                                         Error *error);

bool dos_debugging_history(Server *server, Arena *arena, const Value *args, Value **result,
                           Error *error);
bool dos_debugging_debug_list(Server *server, Arena *arena, const Value *args, Value **result,
                              Error *error);

/* Answered at once by the reading thread, even while the program runs. */
bool dos_debugging_key(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error);
bool dos_debugging_key_event(Server *server, Arena *arena, const Value *args, Value **result,
                             Error *error);
bool dos_debugging_speed(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
bool dos_debugging_font(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);
bool dos_debugging_screen(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error);
bool dos_debugging_run_without_debugger(Server *server, Arena *arena, Value **result,
                                        Error *error);
