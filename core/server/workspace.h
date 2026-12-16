/*
 * server/workspace.h — the commands about the project itself: opening it, analysing it,
 * its run settings, the toolchain's state, navigation and completion, and the one still
 * answered by the Python version through the bridge (new project).
 *
 * The project lives in its own arena, replaced when another project is opened. A reload
 * while a debugging session runs keeps the old one alive until the session closes, since
 * the session points to it.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/value.h"
#include "base/vec.h"
#include "server/server.h"

bool workspace_open(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error);
bool workspace_reload(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);
bool workspace_set_program(Server *server, Arena *arena, const Value *args, Value **result,
                           Error *error);
bool workspace_check(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool workspace_suppress(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);
bool workspace_source(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);
bool workspace_run_settings(Server *server, Arena *arena, const Value *args, Value **result,
                            Error *error);
bool workspace_build_type(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error);
bool workspace_tools_status(Server *server, Arena *arena, const Value *args, Value **result,
                            Error *error);
bool workspace_definition(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error);
bool workspace_references(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error);
bool workspace_completions(Server *server, Arena *arena, const Value *args, Value **result,
                           Error *error);
bool workspace_signature(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);

/* Creates a project (toolchain/new_project) without opening it: the UI opens the folder
   it answers with. */
bool workspace_new_project(Server *server, Arena *arena, const Value *args, Value **result,
                           Error *error);

/* Puts the toolchain's folders in front of PATH (nasm, gdb, the DLLs of the programs it
   builds) and returns asmdbg's own nasm; empty when it is not installed (then the nasm of
   PATH is used). */
Str workspace_toolchain_nasm(Server *server, Arena *arena);

/* The project's NASM units: the nasm the project names, else asmdbg's, else PATH's. */
[[nodiscard]] bool workspace_units(Server *server, Arena *arena, Vec *units, Error *error);

/* The arguments and working folder of the program: those given to open, else the
   project's; the folder is empty when it is the executable's. */
Vec workspace_run_arguments(const Server *server);
Str workspace_run_folder(const Server *server);
