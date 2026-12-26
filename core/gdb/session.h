/*
 * gdb/session.h — one debugging session of an x86-64 program through gdb.
 *
 * The session starts gdb (gdb/client), loads the program and, when the project is known,
 * builds the .asm source map (gdb/srcmap): gdb has no line information for .asm files, so
 * breakpoints on .asm lines become breakpoints on addresses, and stepping by .asm line is
 * done instruction by instruction until the source line changes.
 *
 * The program runs to main first (start); there the map is placed and checked, and pending
 * .asm breakpoints are set. Every way of running (continue, step, finish...) returns a
 * GdbStop: why the program stopped, where, or how it exited.
 *
 * What the static analysis knows is used too: the stack depth of each instruction finds the
 * return addresses of asm functions without unwind information (full backtrace, finish), and
 * the crash explanation (gdb/explain) quotes findings on the call chain.
 *
 * Everything the session keeps lives in its own arena. Functions that return data take the
 * caller's arena for it: a session lives for many requests, each with its own arena. gdb's
 * reader thread updates the libraries, the program output, the state and the pid; the
 * session's lock guards them.
 *
 * Messages for the user are Portuguese, as in the Python version (they reach the UI).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "analysis/project.h"
#include "analysis/stack.h"
#include "base/arena.h"
#include "base/error.h"
#include "base/file.h"
#include "base/process.h"
#include "base/str.h"
#include "base/thread.h"
#include "base/vec.h"
#include "gdb/client.h"
#include "gdb/srcmap.h"

typedef enum : uint8_t {
    GDB_STATE_IDLE,             /* loaded, never run */
    GDB_STATE_RUNNING,
    GDB_STATE_STOPPED,
    GDB_STATE_EXITED,
} GdbState;

typedef struct {
    uint64_t from;
    uint64_t to;
} GdbRange;

/* A DLL (or shared library) the program loaded. */
typedef struct {
    Str path;
    Vec ranges;                 /* GdbRange */
} GdbLibrary;

/* Why the program stopped, from gdb's *stopped record. */
typedef struct {
    Str reason;                 /* breakpoint-hit, end-stepping-range, signal-received,
                                   exited-normally, exited, timeout, gdb-exited... */
    Str signal;                 /* SIGSEGV...; empty when none */
    Str meaning;
    bool has_address;
    uint64_t address;
    Str function;
    bool has_exit_code;
    int64_t exit_code;
    Str breakpoint;             /* the breakpoint number; empty when none */
    Value *raw;                 /* the whole record, for fields the caller wants */
} GdbStop;

bool gdb_stop_exited(const GdbStop *stop);
bool gdb_stop_crashed(const GdbStop *stop);

typedef struct {
    int level;
    uint64_t address;
    Str function;               /* empty: unknown */
    Str file;                   /* gdb's file (C sources); empty when none */
    int line;                   /* 0 when none */
    const NasmSourceLine *asm_line;     /* the .asm line, from the map */
    bool is_from_gdb;           /* listed by gdb, not found by the walk over asm frames */
} GdbFrame;

/* "game.asm:36", "main.c:12" or "0x401000". */
Str gdb_frame_where(Arena *arena, const GdbFrame *frame);

typedef struct {
    Str name;
    uint64_t value;
} GdbRegister;

/* What the static analysis says about the program, computed once per session. */
typedef struct {
    Program program;
    StackModel stack;
    Vec findings;               /* Finding *: the project's findings (empty if it failed) */
} GdbAnalysis;

typedef struct {
    Str file;                   /* absolute */
    int line;
} GdbPendingBreak;

typedef struct {
    Str program;                /* the executable, absolute */
    Vec arguments;              /* Str */
    Str working_directory;      /* empty: the executable's folder */
    Str gdb;                    /* empty: gdb_find decides */
    const Str *environment;     /* for gdb and the program; nullptr: inherit */
    size_t environment_count;
    const Project *project;     /* nullptr: no .asm map, no analysis */
    bool new_console;           /* the program gets a console of its own (Windows) */
    /* asmdbg-console-host: with a console of its own, it keeps the program's console open
       after the program exits (exit code and "press a key"); empty: not held. */
    Str console_host;
} GdbSessionOptions;

/* Called on gdb's reader thread for every event record, after the session saw it. */
typedef void (*GdbEventListener)(void *context, const MiRecord *record);

typedef struct {
    Arena arena;                /* the session's own memory; only the session's thread */
    GdbClient client;
    Str program;
    Str working_directory;
    bool has_stamp;
    FileStamp stamp;            /* the executable when the session opened */
    const Project *project;
    bool new_console;
    Str console_host;

    Mutex lock;                 /* guards the fields up to `last_stop` */
    Arena event_arena;          /* libraries and output, written by the reader thread */
    Vec libraries;              /* GdbLibrary */
    StrBuilder output;          /* what the program wrote through gdb */
    GdbState state;
    bool has_pid;
    uint32_t pid;
    GdbEventListener listener;
    void *listener_context;

    bool has_last_stop;
    GdbStop last_stop;          /* in the session's arena */

    NasmSymbolTable *tables;    /* one per unit, when there is a project */
    size_t table_count;
    GdbSourceMap *source_map;   /* nullptr without a project */
    Vec pending_breaks;         /* GdbPendingBreak, set at start */
    Vec register_names;         /* Str, asked once */
    bool has_analysis;
    GdbAnalysis analysis;
    Process console_holder;     /* asmdbg-console-host attach, while the program runs */
    bool has_console_holder;
} GdbSession;

/* Starts gdb, loads the program and, with a project, builds the .asm map. The session must
   stay where it is until gdb_session_close. Fails when gdb is not found or does not start,
   the program cannot be loaded, or the project's units cannot be read or assembled. */
[[nodiscard]] bool gdb_session_open(GdbSession *session, const GdbSessionOptions *options,
                                    Error *error);

/* Ends gdb (and with it the program) and the console holder, and frees everything. */
void gdb_session_close(GdbSession *session);

/* Set before running; called for every event record (program output, libraries...). */
void gdb_session_set_listener(GdbSession *session, GdbEventListener listener, void *context);

/* Whether the executable was written again (or deleted) since the session opened: gdb, the
   map and every address resolved belong to the old build. */
bool gdb_session_program_changed(const GdbSession *session);

GdbState gdb_session_state(GdbSession *session);

/* The program's output so far, copied into `arena`. */
Str gdb_session_output(GdbSession *session, Arena *arena);

/* The loaded libraries, copied into `arena` (GdbLibrary). */
Vec gdb_session_libraries(GdbSession *session, Arena *arena);

/* ------------------------------------------------------------------ running */

/* The stop of the last run command, or false when none ran. */
bool gdb_session_last_stop(const GdbSession *session, GdbStop *stop);

/* Runs to main (or the first instruction), places and checks the .asm map, holds the
   program's console and sets the pending .asm breakpoints. Timeouts are in seconds;
   GDB_WAIT_FOREVER waits as long as it takes. */
[[nodiscard]] bool gdb_session_start(GdbSession *session, Arena *arena, double timeout,
                                     GdbStop *stop, Error *error);

/* start, then: a breakpoint where it stopped counts as hit; else continue. */
[[nodiscard]] bool gdb_session_run(GdbSession *session, Arena *arena, double timeout,
                                   GdbStop *stop, Error *error);

/* After start: when a user breakpoint sits where the program stopped, the stop counts as
   that breakpoint (continuing would step over it). False when there is none. */
bool gdb_session_breakpoint_stop(GdbSession *session, Arena *arena, const GdbStop *stop,
                                 GdbStop *hit);

typedef enum : uint8_t {
    GDB_CONTINUE,
    GDB_STEP,
    GDB_NEXT,
    GDB_STEP_INSTRUCTION,
    GDB_NEXT_INSTRUCTION,
    GDB_FINISH,
} GdbExecution;

/* Runs one of gdb's execution commands and waits for the program to stop. */
[[nodiscard]] bool gdb_session_execute(GdbSession *session, Arena *arena, GdbExecution what,
                                       double timeout, GdbStop *stop, Error *error);

/* Waits for the next stop (after a command that resumed the program). */
void gdb_session_wait_stop(GdbSession *session, Arena *arena, double timeout, GdbStop *stop);

/* step (`into`) or next by .asm line: instruction by instruction until the source line
   changes. Outside the map, gdb's own step and next. */
[[nodiscard]] bool gdb_session_step_line(GdbSession *session, Arena *arena, bool into,
                                         double timeout, GdbStop *stop, Error *error);

/* "Step out" of an asm function: a temporary breakpoint on the return address, which the
   stack depth of the current instruction locates. Without it, gdb's finish. */
[[nodiscard]] bool gdb_session_finish_asm(GdbSession *session, Arena *arena, double timeout,
                                          GdbStop *stop, Error *error);

/* Asks gdb to pause the running program. */
[[nodiscard]] bool gdb_session_interrupt(GdbSession *session, Error *error);

/* Ends the program through the system, without gdb (which may be busy waiting). */
bool gdb_session_terminate_program(GdbSession *session);

/* Kills the program through gdb; the session counts it as exited. */
void gdb_session_kill(GdbSession *session);

/* ------------------------------------------------------------------ breakpoints */

/* A breakpoint at a function, `file:line` (C or .asm; a relative .asm path starts at the
   project root) or `*address`. Its number goes to `number` ("3", or "3,4" for an .asm line
   with several addresses, or "pendente" before the first run). */
[[nodiscard]] bool gdb_session_break_insert(GdbSession *session, Arena *arena, Str location,
                                            bool temporary, Str condition, Str *number,
                                            Error *error);

[[nodiscard]] bool gdb_session_break_delete(GdbSession *session, Arena *arena, Str number,
                                            Error *error);

/* A hardware watchpoint on an expression; `kind` is "write", "read" or "access". */
[[nodiscard]] bool gdb_session_watch(GdbSession *session, Arena *arena, Str expression,
                                     Str kind, Str *number, Error *error);

/* ------------------------------------------------------------------ state */

/* The registers with a value, in gdb's order (GdbRegister). */
[[nodiscard]] bool gdb_session_registers(GdbSession *session, Arena *arena, Vec *registers,
                                         Error *error);

/* The value of one register from a list of gdb_session_registers. */
bool gdb_register_value(const Vec *registers, const char *name, uint64_t *value);

/* The first four numbers gdb shows for xmmN as floats (fewer when it shows fewer); -1 when
   gdb cannot show the register or a number is not one. */
int gdb_session_xmm(GdbSession *session, Arena *arena, int n, double floats[4]);

/* The 128 bits of xmm0 to xmm15 as gdb has them. */
typedef struct {
    int number;
    Str hex;                    /* 32 lower-case digits, bit 127 first */
} GdbVectorRegister;

/* The xmm registers gdb can show now, by number (GdbVectorRegister); empty on failure. */
Vec gdb_session_vectors(GdbSession *session, Arena *arena);

/* Windows' number for the thread gdb has selected; false when gdb does not say. */
bool gdb_session_thread_id(GdbSession *session, Arena *arena, uint32_t *thread_id);

/* `size` bytes at `address`; false when the memory cannot be read. */
bool gdb_session_read_memory(GdbSession *session, Arena *arena, uint64_t address, size_t size,
                             Str *bytes);

[[nodiscard]] bool gdb_session_evaluate(GdbSession *session, Arena *arena, Str expression,
                                        Str *value, Error *error);

/* The address of a symbol in the running program; false when unknown. */
bool gdb_session_symbol_address(GdbSession *session, Arena *arena, Str name, uint64_t *address);

/* The .asm line at an address, or nullptr. */
const NasmSourceLine *gdb_session_asm_line(const GdbSession *session, uint64_t address);

/* The frames gdb knows (GdbFrame), at most `limit`. */
[[nodiscard]] bool gdb_session_backtrace(GdbSession *session, Arena *arena, int limit,
                                         Vec *frames, Error *error);

/* A backtrace that crosses asm functions without unwind information: from the first frame
   in .asm on, the stack depth of each instruction says where its return address is. */
[[nodiscard]] bool gdb_session_full_backtrace(GdbSession *session, Arena *arena, int limit,
                                              Vec *frames, Error *error);

typedef struct {
    uint64_t address;
    Str text;
} GdbInstruction;

/* The instructions in [start, end) in Intel syntax (GdbInstruction). */
[[nodiscard]] bool gdb_session_disassemble(GdbSession *session, Arena *arena, uint64_t start,
                                           uint64_t end, Vec *instructions, Error *error);

/* The instruction at `address`; false when gdb cannot disassemble there. */
bool gdb_session_instruction_at(GdbSession *session, Arena *arena, uint64_t address, Str *text);

/* The library whose ranges include `address`, copied into `arena`; false when none does. */
bool gdb_session_library_of(GdbSession *session, Arena *arena, uint64_t address,
                            GdbLibrary *library);

/* The function, file and line gdb gives for an address (empty/0 when unknown). */
void gdb_session_symbol_at(GdbSession *session, Arena *arena, uint64_t address, Str *function,
                           Str *file, int *line);

/* Runs a console command and returns its output. */
[[nodiscard]] bool gdb_session_console(GdbSession *session, Arena *arena, Str command,
                                       Str *text, Error *error);

/* Sends a raw MI command (for the server's attach). */
[[nodiscard]] bool gdb_session_command(GdbSession *session, Arena *arena, Str command,
                                       double timeout, MiRecord *answer, Error *error);

/* The static analysis of the project, computed on first use; nullptr without a project. */
const GdbAnalysis *gdb_session_analysis(GdbSession *session);

/* Places and checks the .asm map now (after an attach). */
void gdb_session_resolve_map(GdbSession *session, Arena *arena);
