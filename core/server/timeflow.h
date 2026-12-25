/*
 * server/timeflow.h — the TimeFlow commands of the server: start and stop a recording on the
 * stopped DOS session (FX1a), save it to a .tflow file and open one (FX1b), and ask the
 * recording questions — the runs and the lines they executed, the passes (frames) through a
 * source line, the value of a symbol or address at any tick, its last write, the write
 * journal of a stretch of time, the screen, the recorded sources, symbols and static facts.
 *
 * Every question is answered from the recording and its info (timeflow/tflow.h), never from
 * the live machine or the project: flow_start builds the info from the session (source map,
 * symbols, sources, static facts), and a file brings its own. So a recording opened from a
 * file, in another folder and without the project, answers exactly as the one just made.
 * While a file is open (flow_open, until flow_close or flow_start) the questions go to it.
 * Ticks count instructions from the start of the recording; "tick" absent = the end.
 *
 *     flow_start      {ring_mb?}                       -> status
 *     flow_stop                                        -> status
 *     flow_status                                      -> {recording, base_tick, now_tick,
 *                                                          runs, writes, dropped_*, used, ring,
 *                                                          file?}
 *     flow_save       {path, view?}                    -> {path, bytes}  (view: the window's
 *                                                          state to keep in the file, FX4e)
 *     flow_open       {path}                           -> status + {machine, program, root,
 *                                                          view}
 *     flow_close                                       -> {closed}
 *     flow_runs       {from?, to?, limit?}             -> {runs: [...], truncated}
 *     flow_hits       {from?, to?}                     -> {lines: [{file, line, count}]}
 *     flow_frames     {file, line} | {symbol} | {addr} -> {addr, ticks: [...]}
 *     flow_value      {symbol | addr, size?, tick?}    -> {addr, size, tick, hex}
 *     flow_last_write {symbol | addr, size?, tick?}    -> {found, tick, at, file, line, text,
 *                                                          origin, old_hex, new_hex, ...,
 *                                                          outside?}
 *     flow_writes     {from?, to?, limit?}             -> {writes: [...], truncated}
 *     flow_screen     {tick?, pixels?}                 -> the `screen` shape at that tick
 *     flow_sources                                     -> {sources: [path]}
 *     flow_source     {file}                           -> {file, text}
 *     flow_symbols                                     -> {symbols: [{name, addr, size}]}
 *     flow_facts      {symbol?}                        -> {facts: [{addr, symbol, flags, ...}]}
 *     flow_at         {tick?, around?}                 -> {tick, end, addr, file, line, src,
 *                                                          text, function, label, runs,
 *                                                          current, run_index}
 *     flow_loops      {limit?}                         -> {loops: [...], suggested}
 *     flow_changes    {symbol | addr, size?, from?, to?, limit?}
 *                                                      -> {addr, size, changes, truncated}
 *     flow_segments   {symbol? | addr?, limit?}        -> {candidates, suggested} or
 *                                                         {addr, function, segments}
 *     flow_compare    {a: {from, to}, b: {from, to}}   -> {steps, columns, only, divergences,
 *                                                          hidden, truncated}
 *     flow_compare_at {side, tick, around?}            -> {tick, other_tick, columns, current}
 *     flow_mark       {tick, label?}                   -> {marks}
 *     flow_unmark     {tick}                           -> {marks, removed}
 *     flow_marks                                       -> {marks}
 *     flow_view                                        -> {view: text | null}   (FX4e)
 *
 * x86-64 (server/timeflow_x64.c, phase FX3a): the program built by `asmdbg timeflow build`
 * records by itself; these start it, pause it at the frame marker (where its recording is
 * read and becomes the one the questions above go to), let it go on and end it.
 *
 *     flow_x64_start  {program, args?, ring_mb?, screen?}
 *                                                      -> {pid, ring, chunks, chunk_size,
 *                                                          instructions, blocks, unseen,
 *                                                          facts, has_frame, screen,
 *                                                          screen_budget}
 *     flow_x64_status                                  -> {running, paused, exited, frames, ...}
 *     flow_x64_pause  {timeout_ms?}                    -> status + {frames, read}
 *     flow_x64_resume                                  -> {resumed}
 *     flow_x64_stop                                    -> status
 *     flow_x64_live   {after?, max_width?, max_height?} -> status + {seconds, captures, ...,
 *                                                          capture?}   (phase FX3b);
 *                                                          capture_method: "stream" |
 *                                                          "printwindow" (FX6b)
 *     flow_x64_mark   {label?}                         -> {frame, pending}
 *     flow_x64_suggest                                 -> {file, line, label, shows, span,
 *                                                          candidates: [{file, line, label,
 *                                                          shows, span}]} | null (FX4e: every
 *                                                          loop, the suggested first)
 *     flow_x64_rates  {root?}                          -> {ring, screen_30, screen_60: {mb_s,
 *                                                          measured, seconds}}  (FX4b1)
 *     flow_suggest_align {limit?}                      -> {addr, function, reason, checked}
 *                                                          | {addr: null}       (FX4b1)
 *     flow_outside                                     -> {outside: [{addr, size, tick, since,
 *                                                          since_start, symbol}]} (FX4b2)
 *
 * ring_mb is everything the recording may keep: with screen (30 or 60 captures a second,
 * only with a frame marker) part of it goes to the captures, in the proportion of the rates
 * the project's last recording measured (server/timeflow_rates.c; flow_x64_rates gives them,
 * with the defaults when there is none yet). flow_x64_suggest proposes the frame marker of
 * the open project from its code (analysis/frame_marker).
 *
 * flow_x64_stop reads the recording at the frame marker when the program gets there within
 * a second; otherwise (no marker, or the program does not come back to it) it suspends the
 * program's main thread and takes the record pointer from its TLS slot, so what was
 * recorded up to the last complete record is kept (FX4b1), and only then ends the program.
 *
 * flow_suggest_align (FX4b1) chooses the function to line A and B up with: among the
 * candidates of flow_segments (fewest entries first), the first whose first two entries,
 * compared over their beginning, show a divergence that sent a write elsewhere (`moved`);
 * else the first candidate (reason "moved" or "entries").
 *
 * Writes the journal does not see (FX4b2, server/timeflow_outside.c): at every pause at the
 * frame marker the program's memory is compared with the recording; each difference becomes a
 * write of origin "outside" at the pause and an entry of flow_outside (between `since` and
 * `tick`). flow_last_write adds "outside" {written, since, tick, since_start, writers} when its
 * value comes from such a write, or when `tick` falls in such a stretch (the value shown may
 * still be the old one); writers = calls outside the project that got the address and
 * instructions whose writes are not journaled that ran in the stretch, latest first ({kind
 * "call"|"unseen", addr, file, line, text, callee, library, symbol, passes, last_tick}).
 *
 * The questions that move through the recording (flow_at, flow_changes, flow_value,
 * flow_last_write, flow_screen) go through an index of it (timeflow/index.h), built on the
 * first question after the recording changed (server/timeflow_browse.c).
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/value.h"
#include "server/server.h"
#include "timeflow/compare.h"
#include "timeflow/index.h"
#include "timeflow/recording.h"
#include "timeflow/tflow.h"
#include "timeflow/x64_ring.h"

/* The recording the questions go to: the open file, else the x86-64 recording read at the
   last pause, else the live DOS recording. */
typedef struct {
    const TfRecording *recording;
    const TfInfo *info;
    bool is_recording;          /* still growing (live only) */
    Str file;                   /* the open file; empty for the live recording */
    const TfScreens *screens;   /* captures of the program's window (x86-64), or nullptr */
    Mutex *screens_lock;        /* held to read them while they still grow, or nullptr */
} TimeflowView;

[[nodiscard]] bool timeflow_view(Server *server, TimeflowView *view, Error *error);

bool timeflow_is_dos(const TimeflowView *view);

/* The machine's code as the questions need it: the address of each instruction of a run
   (uint64_t, in order), where an address falls in a run (TfIndexInRun, `context` = the
   view; -1 when it is not there) and whether a run ends in a jump. DOS decodes the recorded
   memory; x86-64 walks the recorded lines and the JUMP list of the info.
   timeflow_machine gives A x B (timeflow/compare.h) the same, for the view `view` (which
   must outlive its use). */
void timeflow_run_addresses(const TimeflowView *view, const TfRun *run, Arena *arena,
                            Vec *addresses);
int64_t timeflow_index_in_run(void *context, const TfRun *run, uint64_t address);
bool timeflow_run_ends_in_jump(const TimeflowView *view, const TfRun *run);
TfMachine timeflow_machine(const TimeflowView *view);

/* "file", "line", "src" and "text" of the source line at `address` (null/empty if none). */
void timeflow_set_place(const TimeflowView *view, Value *object, Arena *arena, uint64_t address);

/* The "tick" argument (absent = the end), which the recording must cover. */
[[nodiscard]] bool timeflow_covered_tick(const TfRecording *recording, const Value *args,
                                         uint64_t *tick, Error *error);

/* The index of the view's recording, built again if the recording changed. */
const TfIndex *timeflow_index(Server *server, const TimeflowView *view);

/* The code a question is about: "symbol" (a label) or "addr". Not checked against the
   recorded memory: x86-64 code is outside it (only writable memory is recorded). */
[[nodiscard]] bool timeflow_code_address(const TimeflowView *view, const Value *args,
                                         uint64_t *address, Error *error);

/* The first instruction of `file`:`line`, or of the next line with one, at most
   LINE_ADDRESS_LOOKAHEAD lines on (a label's line has none: `.main_loop:` is the frame
   marker of the instruction under it). */
constexpr int64_t LINE_ADDRESS_LOOKAHEAD = 16;
[[nodiscard]] bool timeflow_line_address(const TimeflowView *view, Arena *arena, Str file,
                                         int64_t line, uint64_t *address, Error *error);

/* The memory a question is about: "symbol" (its recorded size unless "size" says otherwise)
   or "addr" ("size" or 1 byte), inside the program's memory. */
[[nodiscard]] bool timeflow_memory_range(const TimeflowView *view, const Value *args,
                                         uint64_t *address, size_t *size, Error *error);

/* "from" and "to" (absent = the whole recording), and "limit" (absent = 1000, 0 = none). */
[[nodiscard]] bool timeflow_range_of(const TfRecording *recording, const Value *args,
                                     uint64_t *from, uint64_t *to, Error *error);
[[nodiscard]] bool timeflow_limit_of(const Value *args, size_t *limit, Error *error);

/* A run as the protocol shows it: tick, count, start, last and its place. */
Value *timeflow_run_value(const TimeflowView *view, Arena *arena, const TfRun *run);

/* A write as the protocol shows it: tick, at, addr, size, origin, hex (up to 64 bytes) and
   the place of the instruction. */
Value *timeflow_write_value(const TimeflowView *view, Arena *arena, const TfWrite *write);

/* "program", "system" or "debugger". */
const char *timeflow_origin_name(TfOrigin origin);

/* Forgets the recording read from a file, if any. */
void timeflow_close_file(Server *server);

/* What flow_status answers for a view. */
Value *timeflow_status_of(Arena *arena, const TimeflowView *view);

/* Builds server->flow_info from the DOS session, for a recording of `ring` journal bytes
   (server/timeflow_file.c). */
void timeflow_build_info(Server *server, uint64_t ring);

bool timeflow_start(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error);
bool timeflow_stop(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error);
bool timeflow_status(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool timeflow_runs(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error);
bool timeflow_hits(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error);
bool timeflow_frames(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool timeflow_value(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error);
bool timeflow_last_write(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
bool timeflow_writes(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);

/* server/timeflow_browse.c */
bool timeflow_at(Server *server, Arena *arena, const Value *args, Value **result,
                 Error *error);
bool timeflow_loops(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error);
bool timeflow_changes(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);

/* server/timeflow_compare.c */
bool timeflow_segments(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error);
bool timeflow_compare(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);
bool timeflow_compare_at(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
/* The info of the recording the questions go to (the open file, else the x86-64 one, else the
   DOS one), to change what the user adds to it: marks, the window's state. */
TfInfo *timeflow_own_info(Server *server);
bool timeflow_mark(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error);
bool timeflow_unmark(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool timeflow_marks(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error);
bool timeflow_suggest_align(Server *server, Arena *arena, const Value *args, Value **result,
                            Error *error);

/* server/timeflow_capture.c: the window of an x86-64 program. */

/* Starts the capture thread (`rate` a second; 0: none) with `budget` bytes of images. */
void timeflow_capture_start(Server *server, int rate, size_t budget);
void timeflow_capture_stop(Server *server);
/* The same before the program ends, when the images come by base/window_stream (which ends
   better while the window is there); PrintWindow has to wait for the end of a paused program,
   and nothing is done. */
void timeflow_capture_stop_stream(Server *server);

/* The ticks of the passes through the view's frame marker (uint64_t, in order; empty
   without a marker), kept until the recording changes. */
const Vec *timeflow_frame_ticks(Server *server, const TimeflowView *view);

/* The frame running at `tick`: the info's first_frame for the first pass, and so on. */
uint64_t timeflow_frame_at(const TimeflowView *view, const Vec *ticks, uint64_t tick);
/* The same with the passes `ticks` whose first is frame `first`. */
uint64_t timeflow_frame_number(const Vec *ticks, uint64_t first, uint64_t tick);

/* "frame_addr" (null without a marker), "first_frame" and "captures". */
void timeflow_set_frame_info(Value *object, Arena *arena, const TimeflowView *view);

/* flow_set_frame {addr | file, line, save?}: makes that instruction the recording's frame
   marker (not while the program still runs: its recorder counts frames by the compiled
   one). Its first pass becomes frame 1 (the recorded marker gets its own numbering back);
   the captures stay numbered by the marker they were taken with (TfInfo.capture_address),
   so the screen of every tick stays the same. With save, an open file is written again
   (through a ".part"). The status, "frames" and "saved" (the path, or null). */
bool timeflow_set_frame(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);

/* A capture as the protocol shows it: capture_frame, ms, width, height, shown_width and
   shown_height (scaled down to fit max_width x max_height; 0 = no limit) and, with
   pixels, "bgra" (base64 of shown_width x shown_height BGRA pixels, top row first). */
Value *timeflow_capture_value(Arena *arena, const TfCapture *capture, int64_t max_width,
                              int64_t max_height, bool with_pixels);

/* flow_screen of an x86-64 recording: {kind: "capture", frame, lag, ...capture} or
   {kind: "none", frame, reason}. */
[[nodiscard]] bool timeflow_screen_capture(Server *server, Arena *arena,
                                           const TimeflowView *view, uint64_t tick,
                                           const Value *args, Value **result, Error *error);

/* A mark made while the program runs: its frame, resolved to the tick of that frame's
   pass when the recording is read. */
typedef struct {
    uint64_t frame;
    Str label;
} TimeflowLiveMark;

/* server/timeflow_x64.c */
void timeflow_x64_close(Server *server);
bool timeflow_x64_start(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);
bool timeflow_x64_status(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
bool timeflow_x64_pause(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);
bool timeflow_x64_resume(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
bool timeflow_x64_stop(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error);
bool timeflow_x64_live(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error);
bool timeflow_x64_mark(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error);
bool timeflow_x64_suggest(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error);

/* server/timeflow_x64_facts.c: the static facts of the project an instrumented program was
   built from (ROOT of ROOT/build-timeflow), at the RVA of their instruction; none when the
   program was not built there or the project cannot be read. `symbol` is the name as the
   unit writes it and `in_unit` the name it has in the executable when several units define
   it (tfx_unit_name). */
typedef struct {
    uint32_t rva;
    Str symbol;
    Str in_unit;
    uint8_t flags;              /* TfFactFlag bits */
    Str callee;                 /* PASSED: the function outside the project it calls */
} TimeflowX64Fact;

Vec timeflow_x64_facts(Server *server, Arena *arena, const TfxMap *map);   /* TimeflowX64Fact */

/* The project folder of a program built in ROOT/build-timeflow (empty: none). */
Str timeflow_x64_project_root(Str program);

/* The C sources of the project at `root` (Str, absolute), as asmdbg reads it (asmdbg.toml or
   what the folder shows): the C units `asmdbg timeflow build` records (phase FX4b1). False
   when the project cannot be read. */
bool timeflow_project_c_units(Arena *arena, Str root, Vec *units);

/* Adds `facts` (TimeflowX64Fact) to an info of the same program loaded at `image_base`, with
   the hidden writers (phase FX4b2): the calls outside the project that get a variable's
   address (PASSED facts, with the DLL from the map's imports) and the instructions whose
   writes the journal does not see (TFX_INSTRUCTION_UNSEEN); then finishes it again. */
void timeflow_x64_add_facts(TfInfo *info, const Vec *facts, const TfxMap *map,
                            uint64_t image_base);

/* server/timeflow_outside.c: writes the journal does not see (phase FX4b2). */

/* Before the ring is read again with base tick `base_tick`: the memory changes found at
   earlier pauses that the base now covers leave server->flow_x64_outside for
   server->flow_x64_patched, and every patched range comes back as the bytes the last
   recording had at `base_tick` there (TfxOutside, from `arena`), for the caller to put into
   the new base (the runtime's own base never has them). */
Vec timeflow_outside_rebase(Server *server, Arena *arena, uint64_t base_tick);

/* The program waits at the frame marker and its recording was just read: compares its real
   memory with the rebuilt one, and puts every difference into the recording (a
   TF_ORIGIN_OUTSIDE write seen from the pause), into the info (TfOutside, with the ticks
   between which it was written) and into server->flow_x64_outside. */
void timeflow_outside_verify(Server *server);

/* For flow_last_write of [address, address + size) at `tick`: when the value there comes
   from a write outside the recording, or may be stale because one came later before a
   pause, sets "outside" {written, since, tick, since_start, writers: [...]} in `result`. */
void timeflow_outside_explain(const TimeflowView *view, const TfIndex *index, Arena *arena,
                              uint64_t address, size_t size, uint64_t tick, Value *result);

bool timeflow_outside(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);

/* server/timeflow_rates.c: MB/s each stream of an x86-64 recording takes (phase FX4b1). */
enum {
    TIMEFLOW_RATE_RING = 0,         /* block ids + write journal */
    TIMEFLOW_RATE_SCREEN_30 = 1,    /* captures at 30 a second */
    TIMEFLOW_RATE_SCREEN_60 = 2,
    TIMEFLOW_RATE_STREAMS = 3,
};

typedef struct {
    double mb_s[TIMEFLOW_RATE_STREAMS];
    double seconds[TIMEFLOW_RATE_STREAMS];      /* of the recording that measured it */
    bool is_measured[TIMEFLOW_RATE_STREAMS];    /* false: the default rate */
} TimeflowRates;

/* The rates the last recording of the project at `root` measured, defaults for the rest. */
TimeflowRates timeflow_rates_load(Arena *arena, Str root);

/* Measures the recording read now (the program waits at a pause, was stopped, or `end` is
   when it stopped running) and keeps the rates for the project. */
void timeflow_rates_measure(Server *server, Arena *arena, double end);

Value *timeflow_rates_value(Arena *arena, const TimeflowRates *rates);

bool timeflow_x64_rates(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);

/* server/timeflow_file.c */
bool timeflow_save(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error);
bool timeflow_open(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error);
bool timeflow_close(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error);
bool timeflow_view_state(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error);
bool timeflow_screen(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool timeflow_sources(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);
bool timeflow_source(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool timeflow_symbols(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error);
bool timeflow_facts(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error);
