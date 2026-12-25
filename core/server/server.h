/*
 * server/server.h — the state of `asmdbg serve`, the JSON protocol the desktop UI
 * speaks, and the way messages go out.
 *
 * One JSON object per line on standard input and output, as the Python server of asmdbg 0.4
 * (asmdbg/ui/server.py) did, so the UI did not change when the server became C:
 *
 *     request:  {"id": 1, "cmd": "open", "args": {...}}
 *     answer:   {"id": 1, "ok": true, "result": {...}}  or  {"id": 1, "ok": false, "error": "..."}
 *     event:    {"event": "stopped" | "output" | "library" | "running" | "log" | ..., ...}
 *
 * Requests are served in order by a worker thread, so a command that runs the program
 * (continue, step) can wait as long as the program runs. A few commands are answered at
 * once by the reading thread, even while the program runs: pausing it, the documentation,
 * completion, the keyboard and screen of a DOS program, and running without the debugger.
 * "kill" also asks the running program to stop before it joins the queue, so the command
 * waiting for it returns.
 *
 * Four locks keep the threads apart: one for writing lines, one for the project and what
 * is derived from it (navigation index, catalog), taken by the commands that read or change
 * them, one for the session pointers: only the worker opens and closes sessions, and the
 * reading thread holds that lock while it touches a session, and one for the documentation
 * index.
 *
 * The reading thread and the worker are in server/serve; the commands themselves in
 * server/workspace (project, analysis, navigation), server/documentation, server/debugging
 * (gdb sessions and what both debuggers share) and server/dos_debugging.
 */
#pragma once

#include <stdint.h>
#include <stdio.h>

#include "analysis/c_compiler.h"
#include "analysis/project.h"
#include "base/arena.h"
#include "base/error.h"
#include "base/file.h"
#include "base/process.h"
#include "base/str.h"
#include "base/thread.h"
#include "base/value.h"
#include "base/vec.h"
#include "docs/index.h"
#include "dos/program.h"
#include "dos/session.h"
#include "gdb/session.h"
#include "server/complete.h"
#include "server/navigate.h"
#include "timeflow/compare.h"
#include "timeflow/index.h"
#include "timeflow/recording.h"
#include "timeflow/tflow.h"
#include "timeflow/x64_ring.h"

typedef struct {
    Str id;
    Str file;                   /* absolute */
    int line;
    Str gdb_number;             /* empty: not set in a session (null in the protocol) */
} ServerBreakpoint;

typedef struct {
    Str id;
    Str expression;
    Str kind;
    int session_id;             /* the DOS session's number; 0: not set there */
} ServerDosWatch;

typedef struct {
    Str id;
    int number;
    int ah;                     /* -1: any */
    int session_id;
} ServerDosIntBreak;

typedef struct ServerJob ServerJob;

typedef struct Server {
    Arena arena;                /* state kept while the server runs */
    FILE *output;
    Mutex write_lock;
    Mutex state_lock;           /* the project, the navigation index, the catalog */
    Mutex session_lock;         /* the session pointers, against the reading thread */
    Str own_folder;             /* where asmdbg-console-host is */

    /* The project. */
    bool has_opened;            /* how it was opened, for reload */
    Str opened_config;
    Str opened_root;
    Str opened_program;
    Str opened_folder;
    bool has_project;
    Arena project_arena;
    Project project;
    Vec retired_projects;       /* Arena: projects a live session still points to */
    Str program;                /* the executable; empty: none */
    Vec arguments;              /* Str: set by open; empty: the project's */
    bool is_session_stale;      /* the run settings changed: the next run opens a new one */

    Vec breakpoints;            /* ServerBreakpoint */
    Vec dos_watches;            /* ServerDosWatch */
    Vec dos_int_breaks;         /* ServerDosIntBreak */
    int next_breakpoint;
    bool has_dos_speed;
    int dos_speed;              /* % of the reference 8086 */
    Arena registers_arena;
    Vec previous_registers;     /* GdbRegister: the values at the last stop */

    bool has_navigation;
    Arena navigation_arena;
    NavIndex navigation;
    Vec navigation_sources;     /* Str: the sources the index was built from */
    bool has_libraries;
    Vec libraries;              /* Str, in navigation_arena */
    bool has_catalog;
    Arena catalog_arena;
    LibraryCatalog catalog;
    CCompilerCache c_compiler_cache; /* gcc's last output per C source (state_lock) */

    /* The documentation, loaded on the first request (server/documentation). */
    Mutex docs_lock;
    bool has_docs;
    Arena docs_arena;
    DocsIndex docs;
    FileStamp docs_stamp;

    /* The debugging session: gdb or DOS, at most one. */
    bool has_gdb;
    GdbSession gdb;
    bool has_dos;
    DosSession dos;
    bool has_dos_program;
    Arena dos_program_arena;
    DosProgram dos_program;

    /* TimeFlow (server/timeflow): what the live DOS recording needs to be read (made by
       flow_start), and a recording read from a file by flow_open, which flow_* questions
       answer from while it is open. */
    bool has_flow_info;
    Arena flow_info_arena;
    TfInfo flow_info;
    bool has_flow_file;
    Arena flow_file_arena;
    Str flow_file_path;
    TfInfo flow_file_info;
    TfRecording flow_file_recording;
    TfScreens flow_file_screens;
    /* TimeFlow x86-64 (server/timeflow_x64): the instrumented program started by
       flow_x64_start, its map and shared memory, and the recording read at the last pause,
       which flow_* questions answer from (when no file is open). */
    bool has_flow_x64;
    Process flow_x64_process;
    TfxRing flow_x64_ring;
    Arena flow_x64_arena;
    TfxMap flow_x64_map;
    TfInfo flow_x64_info;
    uint64_t flow_x64_ring_bytes;
    bool has_flow_x64_recording;
    TfRecording flow_x64_recording;
    TfxReadStats flow_x64_stats;
    /* Its window, captured by a thread of the server (server/timeflow_capture) while it
       runs; the lock guards the captures and the counters below. */
    TfScreens flow_x64_screens;
    Mutex flow_x64_capture_lock;
    bool has_flow_x64_capture;
    Thread flow_x64_capture_thread;
    volatile bool flow_x64_capture_stop;
    volatile bool flow_x64_capture_streams;     /* by base/window_stream, not PrintWindow */
    int flow_x64_screen_rate;       /* captures a second; 0: none */
    double flow_x64_started;        /* clock_seconds() at the start */
    uint64_t flow_x64_captures_taken;
    uint64_t flow_x64_captures_skipped; /* no new frame since the last one */
    uint64_t flow_x64_capture_failures;
    double flow_x64_capture_seconds;    /* spent capturing and compressing */
    uint64_t flow_x64_screen_bytes;     /* of every capture taken (also the ones dropped) */
    double flow_x64_paused_seconds;     /* the program waited at a pause (phase FX4b1) */
    double flow_x64_paused_at;          /* clock_seconds() of the pause it waits at; 0: none */
    Vec flow_x64_pending_marks;     /* TimeflowLiveMark: marked while running */
    /* Memory found different from the recording at the pauses (phase FX4b2): put back into
       the journal at every read (TfxOutside, bytes in flow_x64_arena), and the tick of the
       last pause whose memory was compared. */
    Vec flow_x64_outside;
    Vec flow_x64_patched;           /* TfxOutside (no bytes): those the base took over */
    bool has_flow_x64_verified;
    uint64_t flow_x64_verified;
    /* The ticks of the passes through the frame marker of the recording asked last
       (timeflow_frame_ticks), and what they were computed for. */
    Arena flow_frame_arena;
    Vec flow_frame_ticks;
    const TfRecording *flow_frame_recording;
    uint64_t flow_frame_key[3];
    /* The same for the marker the captures are numbered by, when it is another one. */
    Arena flow_capture_arena;
    Vec flow_capture_ticks;
    const TfRecording *flow_capture_recording;
    uint64_t flow_capture_key[3];
    TfIndex flow_index;         /* of the recording the questions go to (timeflow_index) */
    TfCompare flow_compare;     /* the last flow_compare, for flow_compare_at */

    /* "Run without debugging". */
    bool has_nodebug_host;
    Process nodebug_host;
    Thread nodebug_waiter;
    bool has_nodebug_waiter;
    bool has_nodebug_dos;
    DosSession nodebug_dos;
    Thread nodebug_dos_thread;

    /* The worker's queue. */
    Mutex queue_lock;
    Condition queue_changed;
    ServerJob *queue_head;
    ServerJob *queue_tail;
    Thread worker;
} Server;

typedef bool (*ServerCommand)(Server *server, Arena *arena, const Value *args, Value **result,
                              Error *error);

/* Prepares an empty server writing to `output`; it must stay where it is while it runs. */
void server_init(Server *server, FILE *output);

/* Closes the sessions and frees everything. */
void server_free(Server *server);

/* Writes one message (an answer or an event) as a line. Any thread. */
void server_send(Server *server, const Value *message);

/* {"event": "log", "text": ...} */
void server_log(Server *server, Str text);

/* Ends the debugging session (gdb or DOS) and the DOS "run without debugging", forgets the
   registers of the last stop, and frees the projects only that session still used. Worker
   thread only. */
void server_close_session(Server *server);

/* The project, or nullptr when none is open. */
const Project *server_project(const Server *server);
