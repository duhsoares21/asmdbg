/*
 * analysis/effects.h — which registers an instruction reads and writes.
 *
 * Families, not names: `mov al, 1` writes rax. A write narrower than 32 bits (al, ax) keeps
 * the rest of the old value, so it is also listed as partial; a 32-bit write clears the top
 * half, as the processor does, and counts as a full write. Instructions with fixed registers
 * (cdq, mul, syscall, cpuid, string instructions) list them. An instruction the lists do not
 * know reads every register operand and writes the first one.
 */
#pragma once

#include "analysis/regset.h"
#include "nasm/parser.h"

typedef struct {
    RegSet reads;
    int writes[4];              /* RegFamily, in the order the instruction names them */
    int write_count;
    RegSet partial;             /* writes of 8 or 16 bits */
} Effects;

/* The effects of an instruction (an operation of kind NASM_OP_INSTRUCTION). */
Effects effects_of(const NasmOperation *instruction);

/* The register family of an operand: REG_NONE when it is not a tracked register. */
int effects_operand_family(const NasmOperand *operand);
