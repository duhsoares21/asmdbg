/*
 * timeflow/x64_emit.h — what the two x86-64 instrumenters of TimeFlow share (phases FX3a and
 * FX4a): which instructions write memory and how (tfx_classify), where basic blocks end, the
 * code added before and after an instruction to write its records (the layout is in
 * timeflow/x64_layout.h), and the .tfmap section that lists every instrumented instruction.
 *
 * The NASM instrumenter (timeflow/x64_instrument.h) and the one for gcc's assembly
 * (timeflow/gas_instrument.h) emit the same instructions and the same map; only the syntax
 * differs (TfxSyntax), so a program can mix units of both and the reader
 * (timeflow/x64_ring.h) does not know which wrote each part.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"
#include "nasm/parser.h"
#include "timeflow/x64_instrument.h"

typedef enum : uint8_t {
    TFX_SYNTAX_NASM,
    TFX_SYNTAX_GAS,             /* GNU as with .intel_syntax noprefix, as gcc -masm=intel */
} TfxSyntax;

typedef enum : uint8_t {
    TFX_STORE_NONE,
    TFX_STORE_WRITE,            /* a write record after it */
    TFX_STORE_FILL,             /* a fill record before it */
    TFX_STORE_STACK,
    TFX_STORE_UNSEEN,
} TfxStoreKind;

typedef struct {
    TfxStoreKind kind;
    int size;                   /* WRITE: bytes; FILL: element bytes */
    bool has_rep;               /* FILL */
    const NasmOperand *memory;  /* WRITE */
    size_t memory_index;        /* WRITE: which operand */
    unsigned used;              /* registers of the address (bit per GPR index) */
} TfxStore;

/* What `op` (an instruction, read by the NASM parser) does to memory. */
TfxStore tfx_classify(const NasmOperation *op);

/* A jump (jmp, jcc, loop): the map flags it. */
bool tfx_is_jump(Str word);

/* An instruction after which a new basic block starts (jumps, calls, returns...). */
bool tfx_ends_block(Str word);

/* Which imported function each general register points to: gcc calls a DLL's function through
   a register it loaded before (`mov rax, [rel __imp_SwapBuffers]` / `call rax`). */
typedef struct {
    Str pointed[16];
} TfxCalls;

/* Follows `op` and says whether it is a call that shows or paints the window
   (nasm/shows_frame.h), by the function's name, its import (`call [rel __imp_X]`) or a
   register. Zero `calls` at the start of each function. */
bool tfx_is_painting_call(TfxCalls *calls, const NasmOperation *op);

typedef struct {
    Arena *arena;
    TfxSyntax syntax;
    StrBuilder out;             /* the instrumented text */
    Str file;                   /* NASM: where NASM thinks the next line comes from */
    int line;                   /*   (0: unknown, a %line is needed) */
    Vec files;                  /* Str: the map's file table */
    Map file_index;             /* path -> index + 1 */
    StrBuilder map;             /* the map's instruction entries */
    size_t instructions;
} TfxWriter;

void tfx_writer_init(TfxWriter *writer, Arena *arena, TfxSyntax syntax);

/* One added line (indented). */
[[gnu::format(gnu_printf, 2, 3)]]
void tfx_add(TfxWriter *writer, const char *format, ...);

/* The label of instruction `label` (..@tfiN for NASM, .LtfiN for GAS). */
Str tfx_label(TfxWriter *writer, size_t label);

void tfx_add_frame(TfxWriter *writer);
/* Goes right after a painting call. */
void tfx_add_painted(TfxWriter *writer);
void tfx_add_block(TfxWriter *writer, size_t label);
void tfx_add_fill(TfxWriter *writer, const TfxStore *store);
/* `address` is the memory operand's address in the writer's syntax, without a size:
   "[rbx + rcx*4]" for NASM, "\"balls\"[rip+8]" or "[rdx+rax]" for GAS. */
void tfx_add_write(TfxWriter *writer, const TfxStore *store, Str address);

/* The map flags of an instruction. */
unsigned tfx_flags(bool starts_block, const TfxStore *store, bool is_frame, Str word);

/* Adds the instruction's entry to the map (and counts it in `stats`). */
void tfx_map_entry(TfxWriter *writer, size_t label, Str file, int line, unsigned flags);

/* Counts an instrumented instruction in `stats`. */
void tfx_count(TfxStats *stats, const TfxStore *store);

/* Appends the .tfmap section to the output. */
void tfx_put_map(TfxWriter *writer);
