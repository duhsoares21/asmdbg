/*
 * nasm/parser.h — the lines of `nasm -E` as statements.
 *
 * Each preprocessed line becomes a statement with an optional label and at most one
 * operation: an instruction, data (db...), a reservation (resb...), incbin, equ, an assembler
 * directive, or "unknown" with the reason the line could not be read. Unknown lines are not
 * errors of the program: NASM accepted them; they mark what the analysis cannot see into.
 *
 * Local labels (.loop) get their full name (main.loop), as NASM gives them: the parent is
 * the last label that is not local. Labels of `equ`, and the special `..@x` and `..x` labels,
 * do not change the parent.
 *
 * Statements and everything in them live in the arena given to nasm_parser_init.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"
#include "nasm/expr.h"
#include "nasm/keywords.h"
#include "nasm/preprocess.h"
#include "nasm/registers.h"

typedef struct {
    Str name;                   /* the full name: main.loop for .loop */
    bool is_local;              /* written .x (not ..x) */
    bool has_colon;
    bool is_special;            /* ..@x or ..x: does not change the parent */
} NasmLabel;

typedef enum : uint8_t {
    NASM_OPERAND_REGISTER,
    NASM_OPERAND_IMMEDIATE,
    NASM_OPERAND_MEMORY,
} NasmOperandKind;

typedef enum : uint8_t {
    NASM_JUMP_NONE,
    NASM_JUMP_SHORT,
    NASM_JUMP_NEAR,
    NASM_JUMP_FAR,
} NasmJump;

/* [segment: base + index*scale + displacement]; absent parts are nullptr. */
typedef struct {
    const NasmRegister *base;
    const NasmRegister *index;
    int scale;
    const NasmExpr *displacement;   /* the part without registers */
    const NasmRegister *segment;
    bool is_rip_relative;           /* explicit [rel x], [rip + x], or `default rel` */
} NasmMemory;

typedef struct {
    NasmOperandKind kind;
    /* REGISTER: the register as written; MEMORY: the whole operand as written. */
    Str text;
    /* IMMEDIATE and MEMORY: bytes of an explicit size keyword (`dword [x]`, `push qword 1`);
       0 when there is none. */
    int size;
    NasmRegister reg;               /* REGISTER */
    NasmExpr expr;                  /* IMMEDIATE */
    bool is_strict;                 /* IMMEDIATE: `strict` */
    NasmJump jump;                  /* IMMEDIATE: short, near, far */
    NasmMemory memory;              /* MEMORY */
} NasmOperand;

typedef enum : uint8_t {
    NASM_OP_NONE,                   /* a label alone */
    NASM_OP_INSTRUCTION,
    NASM_OP_DATA,
    NASM_OP_RESERVE,
    NASM_OP_INCBIN,
    NASM_OP_EQU,
    NASM_OP_DIRECTIVE,
    NASM_OP_UNKNOWN,
} NasmOpKind;

typedef enum : uint8_t {
    NASM_ITEM_EXPR,
    NASM_ITEM_STRING,
    NASM_ITEM_FLOAT,
    NASM_ITEM_UNINITIALIZED,        /* ? */
} NasmItemKind;

typedef struct {
    NasmItemKind kind;
    Str text;
    NasmExpr expr;                  /* EXPR */
    Str bytes;                      /* STRING: the decoded bytes */
} NasmDataItem;

typedef struct {
    NasmOpKind kind;
    /* INSTRUCTION: the mnemonic; DATA and RESERVE: the keyword (db, resw); DIRECTIVE: the
       name. Always lower case. */
    Str word;
    const NasmExpr *times;          /* the `times` count, or nullptr */

    /* INSTRUCTION */
    const NasmOperand *operands;
    size_t operand_count;
    const Str *prefixes;            /* lock, rep, o16... in order */
    size_t prefix_count;

    /* DATA and RESERVE: bytes per item (db 1, resq 8). */
    int unit;
    const NasmDataItem *items;      /* DATA */
    size_t item_count;
    NasmExpr count;                 /* RESERVE: how many items */

    NasmExpr value;                 /* EQU */
    Str args;                       /* INCBIN, DIRECTIVE: the rest of the line */
    bool is_bracketed;              /* DIRECTIVE: written [section .data] */

    Str text;                       /* UNKNOWN: the line */
    Str reason;                     /* UNKNOWN: why it could not be read */
} NasmOperation;

typedef struct {
    const NasmLine *line;
    const NasmLabel *label;         /* nullptr when there is none */
    NasmOperation op;
} NasmStatement;

/* Reading carries state from line to line: the parent of local labels and `default rel`. */
typedef struct {
    Arena *arena;
    NasmKeywords keywords;
    Str parent;                     /* empty before the first non-local label */
    bool is_default_rel;
} NasmLineParser;

void nasm_parser_init(NasmLineParser *parser, Arena *arena);

/* Reads one line. A line with only a comment, or nothing, gives a statement with no label
   and NASM_OP_NONE. */
NasmStatement nasm_parse_line(NasmLineParser *parser, const NasmLine *line);

/* The statements of every non-blank line, in order. */
Vec nasm_parse_lines(Arena *arena, const Vec *lines);            /* NasmLine -> NasmStatement */

/* The names a global/extern/static/required directive declares, without `:function` and
   similar decorations. */
Vec nasm_directive_names(Arena *arena, Str args);                /* Str */

/* The bytes one copy of a data statement takes (before `times`). */
uint64_t nasm_data_size_once(const NasmOperation *data);
