/*
 * base/process.h — starting other programs and talking to them through pipes.
 *
 * asmdbg drives external tools in two ways:
 *
 *   - run to completion and collect what they printed (nasm -E, nasm -l, git, cmake):
 *     process_run;
 *   - keep them running and exchange text while they work (gdb in MI mode):
 *     process_start, then process_write / process_read, and finally process_wait or
 *     process_kill, and process_close.
 *
 * Programs are started without a console window of their own, since asmdbg runs them in the
 * background. Their standard input never comes from asmdbg's own standard input: the server
 * talks to the UI through it, and a child reading from it would steal the UI's requests.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

typedef struct {
    Str program;                    /* path of the executable, or a name found through PATH */
    const Str *arguments;           /* arguments after the program name */
    size_t argument_count;
    Str working_directory;          /* empty: the current directory */
    const Str *environment;         /* "NAME=value" entries replacing the whole environment; */
    size_t environment_count;       /*   nullptr: the child inherits asmdbg's environment */
    uint32_t timeout_ms;            /* process_run only; 0: wait as long as it takes */
    bool new_console;               /* process_start only: in a console window of its own */
} ProcessCommand;

typedef struct {
    Str standard_output;
    Str standard_error;
    int exit_code;
} ProcessOutput;

/* Whether `name` names a program that can be started: an existing file, or a name found
   through PATH (".exe" is tried when it has no extension). The full path goes to `path`. */
bool process_find_program(Arena *arena, Str name, Str *path);

/* The path of asmdbg's own executable. */
Str process_own_path(Arena *arena);

/* The folder of asmdbg's own executable, where its companion programs live. */
Str process_own_folder(Arena *arena);

/* The value of the environment variable `name` of asmdbg's own process, copied into
   `arena`; false when it is not set. */
bool process_environment_variable(Arena *arena, Str name, Str *value);

/* Sets an environment variable of asmdbg's own process; programs started afterwards
   inherit it. */
void process_set_environment_variable(Str name, Str value);

/* Ends the process with this id (one asmdbg did not start, such as the program gdb runs),
   without waiting. False when there is no such process or it cannot be ended. */
bool process_terminate_id(uint32_t process_id);

/* Runs the program until it exits and collects both output streams in `arena`. Standard
   input is empty. A program that runs past the timeout is killed and reported as an error.
   A non-zero exit code is not an error: it is returned for the caller to judge. */
[[nodiscard]] bool process_run(Arena *arena, const ProcessCommand *command,
                               ProcessOutput *output, Error *error);

/* A running program with a pipe to its standard input and one from its standard output,
   where its standard error also goes (gdb mixes both in its MI stream). */
typedef struct {
    void *process;
    void *input;    /* our end of the child's standard input */
    void *output;   /* our end of the child's standard output and error */
} Process;

/* Starts the program; `timeout_ms` in the command is ignored. */
[[nodiscard]] bool process_start(const ProcessCommand *command, Process *process, Error *error);

/* Sends all of `text` to the program's standard input. */
[[nodiscard]] bool process_write(Process *process, Str text, Error *error);

/* Waits until the program prints something and copies up to `capacity` bytes of it into
   `buffer`. `bytes_read` is 0 when the program has closed its output (usually: exited). */
[[nodiscard]] bool process_read(Process *process, char *buffer, size_t capacity,
                                size_t *bytes_read, Error *error);

/* Starts the program and lets it go: no pipes (its streams are the NUL device), no window,
   nothing to wait for. It keeps running after asmdbg exits. */
[[nodiscard]] bool process_start_detached(const ProcessCommand *command, Error *error);

/* Starts the program without pipes (its streams are the NUL device; a console program gets
   a console of its own when `new_console`), keeping it to wait for, kill or ask its id. */
[[nodiscard]] bool process_start_unattached(const ProcessCommand *command, Process *process,
                                            Error *error);

/* Starts the program in asmdbg's own console, with the console as its standard input,
   output and error (the console host runs the program there). Only process_wait,
   process_kill, process_id and process_close apply to it. */
[[nodiscard]] bool process_start_in_console(const ProcessCommand *command, Process *process,
                                            Error *error);

/* A process asmdbg did not start, to wait for it: only process_wait and process_close
   apply. False when there is no such process. */
bool process_watch_id(uint32_t process_id, Process *process);

/* The system's id of the process. */
uint32_t process_id(const Process *process);

/* Whether the program has exited (its exit code to `exit_code`), without waiting. */
bool process_has_exited(Process *process, int *exit_code);

/* Waits for the program to exit and returns its exit code. */
[[nodiscard]] bool process_wait(Process *process, int *exit_code, Error *error);

/* Ends the program immediately. Doing it to one that already exited is harmless. */
void process_kill(Process *process);

/* Releases the handles. The program itself is not stopped by this. */
void process_close(Process *process);
