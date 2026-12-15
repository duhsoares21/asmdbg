/*
 * dos/session.h — debugging a .COM or .EXE on the 8086 machine, with what the debugger's
 * server asks of any debugging session: run, step, breakpoints, watchpoints, the stack,
 * registers and memory, and going back in time.
 *
 * Addresses are linear (CS * 16 + IP), the same as the source map's and the machine's. Stops
 * use the reasons of the gdb session, so the server and the UI treat both alike:
 *
 *     CPU or DOS fault         -> signal-received, SIGFPE (divide, overflow) or SIGILL
 *     INT 3                    -> signal-received, SIGTRAP
 *     Pause                    -> signal-received, SIGINT
 *     watchpoint               -> watchpoint-trigger (what changed, and who wrote it)
 *     breakpoint on an INT     -> breakpoint-hit (with the interrupt)
 *
 * The machine's history stays on while debugging: going back one instruction, one line, or
 * to the previous breakpoint or writer of a watched address.
 *
 * The map between addresses and source lines is optional (without it, breakpoints go by
 * address or symbol only). Running blocks the calling thread; dos_session_interrupt, from
 * another thread, stops it. Program output reaches the `output` event in pieces: at each
 * line end, every 512 characters, and every 0.1 s while the program runs.
 *
 * Messages are in Portuguese, as the user sees them.
 */
#pragma once

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/thread.h"
#include "base/vec.h"
#include "dos/disasm.h"
#include "dos/machine.h"
#include "dos/srcmap.h"

/* ------------------------------------------------------------------ stops */

typedef struct {
    int id;
    Str expression;
    uint32_t address;           /* the byte accessed */
    bool is_read;
    Str old_hex;                /* the watched bytes before, and now */
    Str new_hex;
    Str by;                     /* where the access happened: "main.asm:12" or "CS:IP" */
    Str instruction;            /* the source text (or disassembly) of that instruction */
    Str text;                   /* the whole description */
} DosWatchInfo;

typedef struct {
    const char *reason;         /* breakpoint-hit, end-stepping-range, signal-received,
                                   exited-normally, exited, watchpoint-trigger */
    const char *signal;         /* SIGFPE, SIGILL, SIGTRAP, SIGINT, or nullptr */
    Str meaning;                /* empty when there is none */
    bool has_address;
    uint32_t address;
    Str function;               /* the symbol at or before the address; empty if none */
    bool has_exit_code;
    int exit_code;
    int breakpoint;             /* the breakpoint hit, or 0 */
    bool is_reverse;            /* a stop of going back in time */
    const char *fault_kind;     /* the machine's fault (divide, invalid...), or nullptr */
    bool has_watch;             /* watchpoint-trigger going forward */
    DosWatchInfo watch;
    bool has_reverse_watch;     /* going back stopped before the last write to a watch */
    int reverse_watch_id;
    Str reverse_watch_expression;
    Str reverse_watch_by;
    bool has_int_break;
    uint8_t int_number;
    int16_t int_ah;             /* -1 when the break is for any AH */
    Str int_text;
} DosStop;

/* ------------------------------------------------------------------ the session */

typedef struct {
    void *context;
    void (*output)(void *context, Str text);
    void (*running)(void *context);
    void (*waiting_input)(void *context, bool waiting);
    void (*speaker)(void *context, int frequency);
} DosSessionEvents;

typedef struct {
    int id;
    Vec addresses;              /* uint32_t */
} DosSessionBreakpoint;

typedef struct {
    int id;
    uint32_t start;
    uint32_t size;
    Str kind;                   /* write, read, access or rw, as asked */
    Str expression;
} DosSessionWatch;

typedef struct {
    int id;
    uint8_t number;
    int16_t ah;                 /* -1 = any */
} DosSessionIntBreak;

typedef enum : uint8_t {
    DOS_SESSION_IDLE,
    DOS_SESSION_STOPPED,
    DOS_SESSION_RUNNING,
    DOS_SESSION_EXITED,
} DosSessionState;

typedef struct {
    Arena arena;
    Str program;                /* absolute */
    Str cwd;
    Str args;
    Str project_root;           /* for relative paths in breakpoints; empty if none */
    bool timer;
    int speed;                  /* % of the reference 8086; 0 = as fast as possible */
    const NasmSourceMap *source_map;     /* may be nullptr */
    /* The byte size of a data symbol, for a watchpoint without a size; 0 if unknown. Set by
       whoever has the symbol tables (dos_program_symbol_size); may be nullptr. */
    void *symbol_context;
    uint64_t (*symbol_size)(void *context, Str name);
    DosSessionEvents events;

    bool has_machine;
    DosMachine machine;
    _Atomic DosSessionState state;
    bool has_last_stop;
    DosStop last_stop;
    bool has_last_fault;
    DosRunStop last_fault;

    Vec breakpoints;            /* DosSessionBreakpoint */
    int next_breakpoint;
    Vec watches;                /* DosSessionWatch */
    Vec int_breaks;             /* DosSessionIntBreak */
    int next_watch;             /* watches and interrupt breaks share the numbers */

    /* Program output not yet given to the `output` event, under output_lock. */
    Mutex output_lock;
    Arena output_arena;
    StrBuilder pending_output;
    size_t pending_characters;
    Condition run_finished;
    bool flusher_running;       /* under output_lock */
    Thread flusher;
} DosSession;

/* Checks that the program exists ("x.com nao existe: compile o projeto primeiro"). The
   session is not started yet. `cwd` empty means the program's folder. Set `events` and
   `symbol_size` after this call. */
[[nodiscard]] bool dos_session_init(DosSession *session, Str program, Str args, Str cwd,
                                    const NasmSourceMap *source_map, Str project_root,
                                    bool timer, Error *error);
void dos_session_free(DosSession *session);

/* Loads the program on a new machine, stopped at its first instruction. */
[[nodiscard]] bool dos_session_start(DosSession *session, DosStop *stop, Error *error);

[[nodiscard]] bool dos_session_continue(DosSession *session, DosStop *stop, Error *error);
[[nodiscard]] bool dos_session_step_instruction(DosSession *session, DosStop *stop,
                                                Error *error);
/* One instruction; a CALL or INT runs to the instruction after it. */
[[nodiscard]] bool dos_session_next_instruction(DosSession *session, DosStop *stop,
                                                Error *error);
/* Runs until a RET, RETF or IRET leaves SP above where it is now. */
[[nodiscard]] bool dos_session_finish(DosSession *session, DosStop *stop, Error *error);
/* Instruction by instruction (stepping over calls unless `into`) until the source line
   changes, at most `max_steps` instructions. */
[[nodiscard]] bool dos_session_step_line(DosSession *session, bool into, int max_steps,
                                         DosStop *stop, Error *error);

/* The stop as a breakpoint hit, when a breakpoint is at its address. */
[[nodiscard]] bool dos_session_breakpoint_stop(DosSession *session, const DosStop *stop,
                                               DosStop *hit);

void dos_session_interrupt(DosSession *session);
void dos_session_kill(DosSession *session);
void dos_session_close(DosSession *session);

/* Keys for the program: a named key ("f1", "up"...) and/or text. */
[[nodiscard]] bool dos_session_feed_keys(DosSession *session, Str text, Str key, Error *error);
void dos_session_key_event(DosSession *session, uint8_t scan, bool down, bool extended);
/* 0 = as fast as possible. */
[[nodiscard]] bool dos_session_set_speed(DosSession *session, int percent, Error *error);

/* "file:line", "*address" or a symbol. */
[[nodiscard]] bool dos_session_break_insert(DosSession *session, Str location, int *id,
                                            Error *error);
/* Numbers separated by commas. */
void dos_session_break_delete(DosSession *session, Str numbers);

/* `expression` = location[,size]; kind = write, read, access or rw. */
[[nodiscard]] bool dos_session_watch(DosSession *session, Str expression, Str kind, int *id,
                                     Error *error);
void dos_session_watch_delete(DosSession *session, int id);
/* "SSSS:OOOO" for a watch's start, as the panel shows it. */
Str dos_session_seg_off(DosSession *session, uint32_t linear);

[[nodiscard]] bool dos_session_int_break(DosSession *session, int number, int ah, int *id,
                                         Error *error);
void dos_session_int_break_delete(DosSession *session, int id);

/* Going back in time. */
[[nodiscard]] bool dos_session_reverse_step_instruction(DosSession *session, DosStop *stop,
                                                        Error *error);
[[nodiscard]] bool dos_session_reverse_step_line(DosSession *session, DosStop *stop,
                                                 Error *error);
/* Back to a breakpoint, or to just before the last write to a watched address. */
[[nodiscard]] bool dos_session_reverse_continue(DosSession *session, DosStop *stop,
                                                Error *error);

typedef struct {
    uint32_t address;
    Str seg_off;
    Str text;                   /* the disassembly */
    const NasmSourceLine *line;  /* may be nullptr */
    Str source;                 /* "main.asm:12", or empty */
} DosHistoryItem;

/* The last `limit` instructions executed, oldest first; `size` and `capacity` of the
   history. */
[[nodiscard]] bool dos_session_history(DosSession *session, Arena *arena, size_t limit,
                                       Vec *items, size_t *size, size_t *capacity,
                                       Error *error);

/* ------------------------------------------------------------------ state */

/* The registers the panel shows: the 16-bit set, or the 386 one once the program used it. */
const char *const *dos_session_register_names(const DosSession *session, int *count);
/* Any register by name (ax, eax, fs...); false if there is no such register or machine. */
bool dos_session_register(const DosSession *session, Str name, uint32_t *value);

[[nodiscard]] bool dos_session_pc(const DosSession *session, uint32_t *pc, Error *error);
/* Copies memory; false when there is no machine. */
bool dos_session_read_memory(const DosSession *session, uint32_t address, void *buffer,
                             size_t size, size_t *copied);
bool dos_session_symbol_address(const DosSession *session, Str name, uint32_t *address);
const NasmSourceLine *dos_session_asm_line(const DosSession *session, uint64_t address);

/* The instruction at `address`, decoded in CS when the address is in it. */
[[nodiscard]] bool dos_session_instruction_at(const DosSession *session, uint32_t address,
                                              DosInstruction *instruction, Error *error);

typedef struct {
    uint32_t address;
    Str text;
} DosDisassemblyLine;

/* Instructions from `start` to `end` (at most 256), starting on a known line boundary. */
[[nodiscard]] bool dos_session_disassemble(const DosSession *session, Arena *arena,
                                           uint32_t start, uint32_t end, Vec *lines,
                                           Error *error);

/* A register, half register, "pc", a symbol or a number, as text. */
[[nodiscard]] bool dos_session_evaluate(const DosSession *session, Arena *arena,
                                        Str expression, Str *value, Error *error);

typedef struct {
    int level;
    uint32_t address;
    Str function;               /* empty if none */
    const NasmSourceLine *line;  /* may be nullptr */
} DosFrame;

/* Frame 0 at the PC, then the return addresses of calls found on the stack. */
[[nodiscard]] bool dos_session_backtrace(const DosSession *session, Arena *arena, int limit,
                                         Vec *frames, Error *error);

typedef struct {
    uint32_t address;
    Str seg_off;
    uint16_t value;
    Str note;                   /* a return address, or the return to DOS; may be empty */
} DosStackWord;

[[nodiscard]] bool dos_session_stack_words(const DosSession *session, Arena *arena, int count,
                                           Vec *words, Error *error);

typedef struct {
    Str text;
    Str cause;
    uint32_t address;
    Str instruction;
} DosExplanation;

/* Why the program stopped, in words, with a hint for faults. */
[[nodiscard]] bool dos_session_explain(const DosSession *session, Arena *arena,
                                       DosExplanation *explanation, Error *error);
