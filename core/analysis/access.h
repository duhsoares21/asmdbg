/*
 * analysis/access.h — what an instruction does with its memory operand: how many bytes it
 * touches, whether it writes them, and what alignment it requires.
 */
#pragma once

#include "nasm/parser.h"

/* Bytes read or written through the memory operand `memory` of `instruction`: the size
   keyword when there is one (dword [x]), else what the instruction implies (scalar SSE: 4
   or 8; packed SIMD: the vector; push/pop: 8; otherwise the general register operand). 0
   when it cannot be told (movzx, lea, jumps, variable-width SIMD). */
int access_width(const NasmOperation *instruction, const NasmOperand *memory);

/* Whether the memory operand at `position` is written (the destination of mov, add...;
   either operand of xchg, xadd, cmpxchg). */
bool access_writes_memory(const NasmOperation *instruction, size_t position);

/* Bytes of alignment the memory operand of a SIMD instruction requires (16 for movaps and
   other legacy SSE with a 128-bit operand; the vector size for vmovaps and the other aligned
   VEX moves); 0 when none. */
int access_simd_alignment(const NasmOperation *instruction);
