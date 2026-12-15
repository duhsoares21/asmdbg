/*
 * gdb/client.h — a running gdb in MI mode, and the conversation with it.
 *
 * gdb runs as `gdb -q -nx --interpreter=mi3`, with its standard error mixed into its
 * standard output. A reader thread takes its output line by line, as long as gdb lives, and
 * sorts each record:
 *   - the answer to a command someone is waiting for (its token matches) goes to that
 *     caller;
 *   - everything else (stops, loaded libraries, program output, console text) goes first to
 *     the listener, if one is set, and then to the event queue, where wait_event looks for
 *     it.
 * Commands carry a token (a growing number) so their answers can be matched even while
 * events arrive in between, and several threads may wait for their own answers at once: the
 * server asks gdb to interrupt while another thread waits for the program to stop.
 *
 * Records cross threads as their text (each in a small arena of its own); whoever takes one
 * parses it again into its own arena.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/process.h"
#include "base/str.h"
#include "base/thread.h"
#include "gdb/mi.h"

/* A timeout that never ends. */
constexpr double GDB_WAIT_FOREVER = -1.0;

constexpr size_t GDB_MAX_WAITERS = 16;

/* Called on the reader thread for every record that is not an awaited answer, before it
   goes to the event queue. The record lives only during the call. */
typedef void (*GdbListener)(void *context, const MiRecord *record);

/* Whether an event is the one wait_event looks for. */
typedef bool (*GdbEventTest)(void *context, const MiRecord *record);

typedef struct GdbMessage GdbMessage;

typedef struct {
    GdbMessage *head;
    GdbMessage *tail;
} GdbQueue;

typedef struct {
    Process process;
    Thread reader;
    Mutex lock;                 /* guards everything below */
    Condition changed;          /* a message arrived, or gdb ended */
    uint64_t last_token;
    uint64_t awaited[GDB_MAX_WAITERS];
    size_t awaited_count;
    GdbQueue answers;           /* answers whose token someone awaits */
    GdbQueue events;
    bool has_ended;             /* gdb's output closed */
    int capturing;              /* console commands in progress */
    Arena console_arena;        /* console text while capturing */
    StrBuilder console;
    GdbListener listener;
    void *listener_context;
} GdbClient;

/* The gdb to use: `requested` (a path, or a name found on PATH), else the ASMDBG_GDB
   environment variable, else `gdb` on PATH. False when none is found.
   TODO(C8): asmdbg's own gdb comes from the toolchain module, before PATH. */
bool gdb_find(Arena *arena, Str requested, Str *path);

/* Starts gdb in `working_directory`. `environment` ("NAME=value" entries) replaces the
   environment of gdb and of the program it runs; nullptr inherits asmdbg's. The client must
   stay where it is until gdb_client_close. */
[[nodiscard]] bool gdb_client_start(GdbClient *client, Str gdb, Str working_directory,
                                    const Str *environment, size_t environment_count,
                                    Error *error);

/* Sets the listener; call it before the first command so no event is missed. */
void gdb_client_set_listener(GdbClient *client, GdbListener listener, void *context);

/* Sends an MI command ("-exec-continue") and waits up to `timeout` seconds for its answer,
   parsed into `arena`. Fails when gdb answers ^error (the message is gdb's), does not answer
   in time ("gdb nao respondeu: ...") or has ended. */
[[nodiscard]] bool gdb_client_command(GdbClient *client, Arena *arena, Str command,
                                      double timeout, MiRecord *answer, Error *error);

/* Runs a console (CLI) command through -interpreter-exec and returns what it printed. */
[[nodiscard]] bool gdb_client_console(GdbClient *client, Arena *arena, Str command,
                                      double timeout, Str *text, Error *error);

/* Takes events from the queue until one passes `test` (nullptr: any), parsed into `arena`.
   Events before it are dropped. When gdb ends, an MI_EXIT record comes back instead. False
   only when the time runs out. */
bool gdb_client_wait_event(GdbClient *client, Arena *arena, GdbEventTest test, void *context,
                           double timeout, MiRecord *event);

/* Asks gdb to exit (waiting a few seconds), kills it if it does not, waits for the reader
   thread and releases everything. */
void gdb_client_close(GdbClient *client);
