/*
 * analysis/facts.h — what each instruction may do with the program's variables, for the
 * TimeFlow file (timeflow/tflow.h): read or write one, use its value as an array index or
 * as an address, or let it decide a conditional jump (and whether that jump keeps a loop
 * going).
 *
 * The TimeFlow compares two recorded passes through the same code and must decide whether
 * a variable that differs between them can do harm. The recording says what happened; these
 * facts say what the code does with the variable afterwards, so that a difference in a
 * counter used as an index is reported and one in a value nobody reads is not.
 *
 * A fact is a possibility, not a proof. Values are followed through registers in source
 * order inside each function: a register loaded from a variable (mov bx, [count]), or
 * computed from one that was, carries the variable until it is written with something else.
 * A use of such a register as base or index of a memory operand is an index use (a base
 * next to a symbol, [table + bx], also counts as one) or, alone ([bx]), an address use
 * (lea computes an address without using it: its result carries the registers instead);
 * the instruction that sets the flags for a conditional jump, and loop/jcxz through cx, make
 * a condition use. Jumps are not followed, so a value that reaches a use only through a jump
 * from further down can be missed, and one that a jump skips can be counted.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "analysis/program.h"
#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

/* The same bits as TfFactFlag (timeflow/tflow.h). */
typedef enum : uint8_t {
    FACT_READ = 1,
    FACT_WRITE = 2,
    FACT_INDEX = 4,
    FACT_POINTER = 8,
    FACT_CONDITION = 16,
    FACT_LOOP = 32,
} FactFlag;

typedef struct {
    size_t unit;
    size_t statement;           /* the instruction */
    Str symbol;                 /* a data label of the project */
    uint8_t flags;              /* FactFlag bits */
} StaticFact;

/* Every fact of the program, by unit and statement, one per (instruction, symbol). */
Vec facts_collect(Arena *arena, const Program *program);           /* StaticFact */
