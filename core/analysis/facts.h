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
 *
 * A register can also hold a variable's address (lea r, [x]; mov r, x; copied or moved by a
 * constant from one that did). A call outside the project (an external name, or through an
 * import pointer [__imp_x]) with such a register as an argument register (rcx, rdx, r8, r9
 * of Win64, and rdi, rsi: an external name may be a SysV wrapper) gets a PASSED fact: the
 * callee may write the variable, and the journal does not see what code outside the project
 * writes (phase FX4b2). A project function that
 * passes an address it received (in rcx, rdx, r8, r9, rdi or rsi) on to such a call makes
 * its own callers' calls PASSED too (a wrapper), with the chain of names as the callee; a
 * jmp outside counts as a call (a tail call). Arguments on the stack are not followed.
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
    FACT_PASSED = 64,           /* its address goes to a call outside the project */
} FactFlag;

typedef struct {
    size_t unit;
    size_t statement;           /* the instruction */
    Str symbol;                 /* a data label of the project */
    uint8_t flags;              /* FactFlag bits */
    Str callee;                 /* PASSED: the function outside the project the address goes
                                   to, through the project functions that pass it on
                                   ("wrapper → SDL_PollEvent") */
} StaticFact;

/* The function a call outside the project goes to (an external name, or the x of an import
   pointer [__imp_x]); empty when the instruction is not such a call. */
Str facts_outside_callee(Arena *arena, const Program *program, size_t unit,
                         const NasmOperation *instruction);

/* Every fact of the program, by unit and statement, one per (instruction, symbol). */
Vec facts_collect(Arena *arena, const Program *program);           /* StaticFact */
