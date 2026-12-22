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
 *     flow_save       {path}                           -> {path, bytes}
 *     flow_open       {path}                           -> status + {machine, program, root}
 *     flow_close                                       -> {closed}
 *     flow_runs       {from?, to?, limit?}             -> {runs: [...], truncated}
 *     flow_hits       {from?, to?}                     -> {lines: [{file, line, count}]}
 *     flow_frames     {file, line} | {symbol} | {addr} -> {addr, ticks: [...]}
 *     flow_value      {symbol | addr, size?, tick?}    -> {addr, size, tick, hex}
 *     flow_last_write {symbol | addr, size?, tick?}    -> {found, tick, at, file, line, text,
 *                                                          origin, old_hex, new_hex, ...}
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
 *
 * x86-64 (server/timeflow_x64.c, phase FX3a): the program built by `asmdbg timeflow build`
 * records by itself; these start it, pause it at the frame marker (where its recording is
 * read and becomes the one the questions above go to), let it go on and end it.
 *
 *     flow_x64_start  {program, args?, ring_mb?}       -> {pid, ring, chunks, chunk_size,
 *                                                          instructions, blocks, unseen,
 *                                                          has_frame}
 *     flow_x64_status                                  -> {running, paused, exited, frames, ...}
 *     flow_x64_pause  {timeout_ms?}                    -> status + {frames, read}
 *     flow_x64_resume                                  -> {resumed}
 *     flow_x64_stop                                    -> status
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
#include "timeflow/index.h"
#include "timeflow/recording.h"
#include "timeflow/tflow.h"

/* The recording the questions go to: the open file, else the x86-64 recording read at the
   last pause, else the live DOS recording. */
typedef struct {
    const TfRecording *recording;
    const TfInfo *info;
    bool is_recording;          /* still growing (live only) */
    Str file;                   /* the open file; empty for the live recording */
} TimeflowView;

[[nodiscard]] bool timeflow_view(Server *server, TimeflowView *view, Error *error);

/* timeflow_view for the questions that decode the machine's code (lines run, passes,
   loops, A x B): only DOS recordings so far; x86-64 ones are refused with a message. */
[[nodiscard]] bool timeflow_view_decoded(Server *server, TimeflowView *view, Error *error);

/* "file", "line", "src" and "text" of the source line at `address` (null/empty if none). */
void timeflow_set_place(const TimeflowView *view, Value *object, Arena *arena, uint64_t address);

/* The "tick" argument (absent = the end), which the recording must cover. */
[[nodiscard]] bool timeflow_covered_tick(const TfRecording *recording, const Value *args,
                                         uint64_t *tick, Error *error);

/* The index of the view's recording, built again if the recording changed. */
const TfIndex *timeflow_index(Server *server, const TimeflowView *view);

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
bool timeflow_mark(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error);
bool timeflow_unmark(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error);
bool timeflow_marks(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error);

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

/* server/timeflow_file.c */
bool timeflow_save(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error);
bool timeflow_open(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error);
bool timeflow_close(Server *server, Arena *arena, const Value *args, Value **result,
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
