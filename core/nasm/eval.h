/*
 * nasm/eval.h — computing the value of an expression tree.
 *
 * A value is either a plain number or an address: an offset inside a section, whose final
 * place only the linker knows. The difference of two addresses in the same section is a
 * number again (`msg_end - msg`), which is how most sizes are written.
 *
 * Numbers are 64 bits, as in NASM; arithmetic wraps around. The operators follow NASM's
 * manual (section 3.5): `/` and `%` are unsigned, `//` and `%%` signed, comparisons signed.
 */
#pragma once

#include <stdint.h>

#include "base/error.h"
#include "base/str.h"
#include "nasm/expr.h"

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
} NasmEvalContext;

typedef enum : uint8_t {
    NASM_EVAL_OK,
    /* Not computable now: an unknown symbol, a float, an operation on addresses whose result
       only the linker knows. The message names what was missing. */
    NASM_EVAL_UNRESOLVED,
    /* Never computable: division by zero, a character constant longer than 8 bytes. */
    NASM_EVAL_INVALID,
} NasmEvalResult;

NasmEvalResult nasm_expr_evaluate(const NasmNode *node, const NasmEvalContext *context,
                                  NasmValue *value, Error *error);
