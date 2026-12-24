/*
 * timeflow/tflow.h — a recording with everything needed to read it later: the `.tflow`
 * file, and the program facts that go into it.
 *
 * A recording (timeflow/recording.h) only knows addresses. To show it, the TimeFlow window
 * also needs to know what the program was when it was recorded: which source line each
 * address is, the names and sizes of its variables, the sources themselves (they may change
 * or disappear afterwards) and what the static analysis knew about each instruction. TfInfo
 * holds that, so the questions asked of a recording (server/timeflow) never look at the
 * project or the live machine: a recording read back from a file, in another folder and
 * without the project, gives the same answers as the one just recorded.
 *
 * The file is a header and a list of chunks, all numbers little-endian:
 *
 *     "TFLOW\r\n\x1a"  version u32
 *     chunk:  tag (4 bytes)  size u64  payload (size bytes)
 *
 *     INFO  machine str, program str, root str, ring u64
 *     RECD  memory_start u64, memory_size u64, base_tick u64, now_tick u64, run_count u64,
 *           write_count u64, dropped_runs u64, dropped_writes u64, has_open u8, open run
 *           (tick u64, count u32, segment u32, start u64, last u64), used u64,
 *           base (memory_size bytes), journal (used bytes, oldest record first)
 *     SRCS  count u32, then per source: path str, text str
 *     LINE  count u32, then per line: address u64, size u32, source u32, line i32, text str
 *     SYMB  count u32, then per symbol: name str, address u64, size u64
 *     FACT  count u32, then per fact: address u64, symbol str, flags u8
 *     MARK  count u32, then per mark: tick u64, label str   (FX2; older files have none)
 *     FRAM  frame marker address u64, first frame u64                 (FX3b, x86-64)
 *           [capture marker address u64, its first frame u64: the marker the SCRN frames
 *           count, when the frame marker was changed after recording]           (FX4d)
 *     JUMP  count u32, then per jump: address u64                     (FX3b, x86-64)
 *     SCRN  count u32, then per capture: frame u64, milliseconds u32, width u32,
 *           height u32, size u32, the compressed image (size bytes)  (FX3b, x86-64)
 *     OUTS  count u32, then per outside write: tick u64, address u64, size u32, since u64,
 *           since_start u8                                            (FX4b2, x86-64)
 *     HIDW  count u32, then per hidden writer: address u64, kind u8, callee str,
 *           library str                                               (FX4b2, x86-64)
 *     VIEW  text str: the TimeFlow window's own state (fixed variables, overlay points),
 *           JSON that the core keeps as is; only when not empty              (FX4e)
 *     END   (empty: the file is complete)
 *
 * where str = length u32 + UTF-8 bytes. A reader skips chunks it does not know, so new
 * chunks can be added without breaking older readers; a change to an existing chunk raises
 * the version, and a file newer than the reader is refused.
 *
 * On DOS the screen is not a chunk of its own: the video memory and the palette are part of
 * the recorded memory (dos/flow.h), so the screen of any tick is rebuilt from the recording.
 * An x86-64 program's window is captured from outside (timeflow/screens.h) and saved as
 * SCRN; FRAM ties the captures' frame numbers to ticks: the passes through the instruction
 * at the frame marker address are frames first_frame, first_frame + 1, ... in order. JUMP
 * lists the instructions that are jumps (jmp, jcc, loop), which the x86-64 machine cannot
 * decode from the recording.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"
#include "timeflow/recording.h"
#include "timeflow/screens.h"

constexpr uint32_t TF_FILE_VERSION = 1;

/* A recorded source file, as it was when recorded. */
typedef struct {
    Str path;                   /* absolute, as the project had it */
    Str text;
} TfSource;

/* The source line of the instruction at `address` (its bytes: [address, address + size)). */
typedef struct {
    uint64_t address;
    uint32_t size;
    uint32_t source;            /* index in TfInfo.sources */
    int32_t line;               /* 1-based */
    Str text;                   /* the line, trimmed */
} TfLine;

/* A named address, with the byte size a value question takes by default. */
typedef struct {
    Str name;
    uint64_t address;
    uint64_t size;
} TfSymbol;

/* What the static analysis says an instruction does with a variable. A fact is a
   possibility seen in the code, not something that happened: the recording says that. */
typedef enum : uint8_t {
    TF_FACT_READ = 1,           /* reads the variable's memory */
    TF_FACT_WRITE = 2,          /* writes it */
    TF_FACT_INDEX = 4,          /* its value is used as an index (or base) into an array */
    TF_FACT_POINTER = 8,        /* its value is used as an address */
    TF_FACT_CONDITION = 16,     /* its value decides a conditional jump */
    TF_FACT_LOOP = 32,          /* ... and that jump keeps or ends a loop */
    TF_FACT_PASSED = 64,        /* a call outside the project gets its address (FX4b2) */
} TfFactFlag;

typedef struct {
    uint64_t address;           /* of the instruction */
    Str symbol;
    uint8_t flags;              /* TfFactFlag bits */
} TfFact;

/* Memory found different from the recording at a live pause (x86-64, phase FX4b2): the
   bytes [address, address + size) were written by something the journal does not see,
   after `since` and before `tick` (the pause, where a TF_ORIGIN_OUTSIDE write puts the real
   bytes). Between `since` and `tick` the recorded value may be the old one. `since_start`:
   `since` is only where the kept recording begins; the write may be older. */
typedef struct {
    uint64_t tick;
    uint64_t address;
    uint32_t size;
    uint64_t since;
    bool since_start;
} TfOutside;

/* Code of the project whose writes the journal cannot see (x86-64, phase FX4b2): a call to
   code outside the project (`callee`, from the DLL `library` when the program imports it)
   or an instruction the instrumentation does not record (string copy, atomic, too wide).
   Which variables it may write comes from the facts at the same address (PASSED for a
   call, WRITE for an instruction; none: its target is computed). */
typedef enum : uint8_t {
    TF_HIDDEN_CALL = 1,
    TF_HIDDEN_UNSEEN = 2,
} TfHiddenKind;

typedef struct {
    uint64_t address;
    TfHiddenKind kind;
    Str callee;
    Str library;
} TfHiddenWriter;

/* A moment the user marked in the recording, to compare from there. */
typedef struct {
    uint64_t tick;
    Str label;                  /* may be empty */
} TfMark;

typedef struct {
    Arena *arena;
    Str machine;                /* "dos" */
    Str program;                /* the recorded executable, absolute */
    Str root;                   /* the project's folder */
    uint64_t ring;              /* journal size asked for when recording */
    Vec sources;                /* TfSource */
    Vec lines;                  /* TfLine, by address (lines at one address keep their order) */
    Vec symbols;                /* TfSymbol, in the order the program defines them */
    Vec facts;                  /* TfFact, by address */
    Vec marks;                  /* TfMark, by tick, one per tick */
    Vec jumps;                  /* uint64_t: addresses of jump instructions, sorted (x86-64) */
    Vec outside;                /* TfOutside, by tick (x86-64) */
    Vec hidden;                 /* TfHiddenWriter, by address after finishing (x86-64) */
    uint64_t frame_address;     /* the frame marker's instruction; 0: none */
    uint64_t first_frame;       /* the frame number of its first pass in the recording */
    /* The marker the window captures are numbered by, when the frame marker was changed
       after recording (flow_set_frame); 0: the frame marker itself. */
    uint64_t capture_address;
    uint64_t capture_first_frame;
    Map symbol_index;           /* name -> index + 1 */
    Str view;                   /* the window's state (VIEW), opaque; empty: none */
} TfInfo;

/* An empty info whose contents live in `arena`. */
void tf_info_init(TfInfo *info, Arena *arena);

/* Adds a source (copied) and returns its index; a path added before keeps its index. */
uint32_t tf_info_add_source(TfInfo *info, Str path, Str text);

/* Adds a line, a symbol, a fact (texts copied). Lines and facts may come in any order:
   tf_info_finish sorts them. A symbol added twice keeps its first place and its last
   address and size. */
void tf_info_add_line(TfInfo *info, uint64_t address, uint32_t size, uint32_t source,
                      int32_t line, Str text);
void tf_info_add_symbol(TfInfo *info, Str name, uint64_t address, uint64_t size);
void tf_info_add_fact(TfInfo *info, uint64_t address, Str symbol, uint8_t flags);

/* Marks `tick` (a mark already there takes the new label); removes the mark of `tick`,
   returning whether there was one. */
void tf_info_set_mark(TfInfo *info, uint64_t tick, Str label);
bool tf_info_remove_mark(TfInfo *info, uint64_t tick);

/* Replaces the window's state kept with the recording (copied; empty removes it). */
void tf_info_set_view(TfInfo *info, Str text);

/* Adds memory found changed outside the recording at a pause (texts none). */
void tf_info_add_outside(TfInfo *info, const TfOutside *outside);

/* Adds a hidden writer (texts copied). */
void tf_info_add_hidden(TfInfo *info, uint64_t address, TfHiddenKind kind, Str callee,
                        Str library);

/* Notes that the instruction at `address` is a jump; whether it is one (after finishing). */
void tf_info_add_jump(TfInfo *info, uint64_t address);
bool tf_info_is_jump(const TfInfo *info, uint64_t address);

/* Sorts lines, facts and jumps by address (stable). Call after adding them, before asking. */
void tf_info_finish(TfInfo *info);

/* The line whose bytes include `address`, or nullptr: the last line starting at or before
   it, if it reaches it (as nasm_srcmap_lookup). */
const TfLine *tf_info_line_at(const TfInfo *info, uint64_t address);

/* The addresses of `file`:`line`, sorted, without repeats. Paths compare as Windows does. */
Vec tf_info_addresses_for(const TfInfo *info, Arena *arena, Str file, int line); /* uint64_t */

const TfSymbol *tf_info_symbol(const TfInfo *info, Str name);
const TfSource *tf_info_source(const TfInfo *info, Str path);

/* Writes the recording and its info to `path` (replacing the file). The recording is read
   only; a run still open is saved as open. */
[[nodiscard]] bool tf_file_save(Str path, const TfInfo *info, const TfRecording *recording,
                                Error *error);

/* Reads a file written by tf_file_save: `info` is filled in (from `arena`, finished) and
   `recording` becomes a stopped recording with the same records, base and ticks (its
   journal is sized to what was saved; free it with tf_recording_free). Fails on a file that
   is not a recording, is cut short, or comes from a newer version. */
[[nodiscard]] bool tf_file_load(Str path, Arena *arena, TfInfo *info, TfRecording *recording,
                                Error *error);

/* The same with the window captures: `screens` (may be nullptr) is saved as SCRN; on load it
   is initialized here (no budget) with the captures of the file, if any. */
[[nodiscard]] bool tf_file_save_with(Str path, const TfInfo *info, const TfRecording *recording,
                                     const TfScreens *screens, Error *error);
[[nodiscard]] bool tf_file_load_with(Str path, Arena *arena, TfInfo *info,
                                     TfRecording *recording, TfScreens *screens,
                                     Error *error);
