/*
 * server/debugging.h — the commands that run and inspect the program: the debugging session
 * (gdb for x86-64, the emulator for DOS), breakpoints, running and stepping, the state shown
 * after each stop, memory, watchpoints, the alignment check, and running without the
 * debugger.
 *
 * The session is opened on first use and closed when the program is opened again, when the
 * executable is rebuilt (everything resolved from the old build would be wrong) or when the
 * run settings changed. Each stop is sent to the UI as a "stopped" event too, because the UI
 * may not be the one that asked (a breakpoint hit while it waits).
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/value.h"
#include "server/server.h"

bool debugging_break_set(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
bool debugging_break_delete(Server *server, Arena *arena, const Value *args, Value **result,
                            Error *error);
bool debugging_break_list(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error);

bool debugging_run(Server *server, Arena *arena, const Value *args, Value **result, Error *error);
bool debugging_start(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool debugging_continue(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);
bool debugging_step(Server *server, Arena *arena, const Value *args, Value **result, Error *error);
bool debugging_next(Server *server, Arena *arena, const Value *args, Value **result, Error *error);
bool debugging_step_instruction(Server *server, Arena *arena, const Value *args, Value **result,
                                Error *error);
bool debugging_next_instruction(Server *server, Arena *arena, const Value *args, Value **result,
                                Error *error);
bool debugging_finish(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);
bool debugging_back(Server *server, Arena *arena, const Value *args, Value **result, Error *error);
bool debugging_kill(Server *server, Arena *arena, const Value *args, Value **result, Error *error);
bool debugging_align_check(Server *server, Arena *arena, const Value *args, Value **result,
                           Error *error);
bool debugging_attach(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);

bool debugging_state(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool debugging_explain(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error);
bool debugging_memory(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);
bool debugging_symbol(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);
bool debugging_evaluate(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);
bool debugging_console(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error);
bool debugging_libraries(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
bool debugging_watch(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool debugging_watch_delete(Server *server, Arena *arena, const Value *args, Value **result,
                            Error *error);
bool debugging_int_break(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
bool debugging_int_break_delete(Server *server, Arena *arena, const Value *args,
                                Value **result, Error *error);

/* Answered at once by the reading thread. */
bool debugging_interrupt(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
bool debugging_run_without_debugger(Server *server, Arena *arena, const Value *args,
                                    Value **result, Error *error);

/* "Stop" with the program running: the worker may be waiting for it to stop. Asks for the
   pause and, if the program does not stop within a second, ends it through the system, so
   the waiting command returns and the queued kill closes the session. Reading thread. */
void debugging_urgent_kill(Server *server);
