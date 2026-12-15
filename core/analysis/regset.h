/*
 * analysis/regset.h — registers as the analysis tracks them, and sets of them.
 *
 * The analysis does not care whether code wrote al, ax, eax or rax: all four are parts of
 * one register, rax, and that is the unit it follows (the "family" of nasm/registers.h).
 * The families tracked are the 16 general purpose registers and xmm0..xmm31 (ymm and zmm
 * are the same registers, wider). That is 48 families, so a set of them fits in one 64-bit
 * word, one bit each: sets are compared, joined and copied without allocating.
 *
 * The Python version kept registers in sets of names and often walked them sorted by name;
 * regset_by_name gives that order, so findings come out in the same order.
 */
#pragma once

#include <stdint.h>

#include "base/str.h"
#include "nasm/registers.h"

typedef uint64_t RegSet;

/* The general purpose families, in the order of the x86 encoding; xmmN is REG_XMM0 + N. */
typedef enum : uint8_t {
    REG_RAX,
    REG_RCX,
    REG_RDX,
    REG_RBX,
    REG_RSP,
    REG_RBP,
    REG_RSI,
    REG_RDI,
    REG_R8,
    REG_R9,
    REG_R10,
    REG_R11,
    REG_R12,
    REG_R13,
    REG_R14,
    REG_R15,
    REG_XMM0,
    REG_FAMILY_COUNT = REG_XMM0 + 32,
} RegFamily;

constexpr int REG_NONE = -1;

static_assert(REG_FAMILY_COUNT <= 64, "a RegSet has one bit per family");

/* The family of a register operand: REG_NONE for registers the analysis does not track
   (segment, x87, mask, control...). */
int regset_family(const NasmRegister *reg);

/* The family called `name` ("rax", "xmm7"), or REG_NONE. */
int regset_family_named(Str name);

/* "rax", "xmm7". */
Str regset_name(int family);

RegSet regset_of(int family);
bool regset_has(RegSet set, int family);

/* The families in the order Python's sorted() gives their names: r10, r11, ..., r8, r9, rax,
   rbp, ..., xmm0, xmm1, xmm10, ... Index 0 to REG_FAMILY_COUNT - 1. */
int regset_by_name(int position);
