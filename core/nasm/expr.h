/*
 * nasm/expr.h — NASM expressions: reading them into a tree and computing their value.
 *
 * Expressions appear in operands (`[rbx + item_size*4]`), data (`dw msg_end - msg`), `times`,
 * `res*`, `equ` and `%if`. They are read once into a tree of NasmNode, which the analysis
 * walks to find symbols and registers, and which nasm_expr_evaluate computes when every
 * name in it has a value.
 *
 * A value is either a plain number or an address: an offset inside a section, whose final
 * place only the linker knows. The difference of two addresses in the same section is a
 * number again (`msg_end - msg`), which is how most sizes are written.
 *
 * Numbers are 64 bits, as in NASM; arithmetic wraps around. Every node and text lives in the
 * arena given to nasm_expr_parse.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    NASM_NODE_NUMBER,
    NASM_NODE_FLOAT,            /* 1.5, 0x1.8p3, __infinity__: kept as text, never computed */
    NASM_NODE_STRING,           /* 'ab' as a number: its bytes, little-endian */
    NASM_NODE_SYMBOL,
    NASM_NODE_REGISTER,         /* only inside memory operands: [rbx + 8] */
    NASM_NODE_HERE,             /* $ */
    NASM_NODE_SECTION_BASE,     /* $$ */
    NASM_NODE_UNARY,
    NASM_NODE_BINARY,
    NASM_NODE_CONDITION,        /* a ? b : c */
} NasmNodeKind;

typedef struct NasmNode NasmNode;

struct NasmNode {
    NasmNodeKind kind;
    char quote;                 /* STRING: the quote it was written with */
    uint64_t number;            /* NUMBER */
    /* FLOAT: as written. STRING: the decoded bytes. SYMBOL: the full name (local labels
       already joined to their parent: .loop -> main.loop). REGISTER: lower case.
       UNARY and BINARY: the operator: "-", "<<", "seg", "float32"... */
    Str text;
    union {
        struct {
            const NasmNode *operand;
        } unary;
        struct {
            const NasmNode *left;
            const NasmNode *right;
        } binary;
        struct {
            const NasmNode *test;
            const NasmNode *if_true;
            const NasmNode *if_false;
        } condition;
    };
};

/* An expression: the text it was read from (trimmed) and its tree. */
typedef struct {
    Str text;
    const NasmNode *root;
} NasmExpr;

/* What reading needs to know about names. */
typedef struct {
    Str local_parent;           /* the label that `.x` names belong to ("" for none) */
    bool registers;             /* read register names as registers, not as symbols */
} NasmNames;

/* Reads `text`. Fails on what NASM would not accept as an expression; the message says
   what was wrong, quoting the text. */
[[nodiscard]] bool nasm_expr_parse(Arena *arena, Str text, NasmNames names, NasmExpr *expr,
                                   Error *error);

/* A number written in any of NASM's forms: 0x1F, 1Fh, $1F, 0b101, 101b, 17q, 0d10, 1_000. */
[[nodiscard]] bool nasm_parse_number(Str token, uint64_t *value, Error *error);

/* Whether `text` is a floating-point literal: 1.5, 1e10, 0x1.8p3, __infinity__... */
bool nasm_is_float_literal(Str text);

/* The tree written back as text, with names already resolved: "msg + 4", "-(a + b)". */
Str nasm_node_text(Arena *arena, const NasmNode *node);

/* The symbol names in the tree, left to right (a name can appear more than once). */
Vec nasm_node_symbols(Arena *arena, const NasmNode *node);      /* of Str */

bool nasm_node_has_register(const NasmNode *node);

/* ------------------------------------------------------------------ values */

typedef struct {
    bool is_address;
    Str section;                /* is_address: the section the offset is in */
    int64_t number;             /* the number, or the offset in the section */
} NasmValue;

NasmValue nasm_value_number(int64_t number);
NasmValue nasm_value_address(Str section, int64_t offset);

/* Gives the value of a symbol; false when it is not known (yet). */
typedef bool (*NasmLookup)(void *context, Str name, NasmValue *value);

typedef struct {
    NasmLookup lookup;
    void *context;
    const NasmValue *here;      /* $, or nullptr when the position is not known */
    const NasmValue *base;      /* $$, or nullptr */
} NasmScope;

typedef enum : uint8_t {
    NASM_EVAL_OK,
    /* Not computable now: an unknown symbol, a float, an operation on addresses whose result
       only the linker knows. The message names what was missing. */
    NASM_EVAL_UNRESOLVED,
    /* Never computable: division by zero, a character constant longer than 8 bytes. */
    NASM_EVAL_INVALID,
} NasmEvalResult;

NasmEvalResult nasm_expr_evaluate(const NasmNode *node, const NasmScope *scope,
                                  NasmValue *value, Error *error);
