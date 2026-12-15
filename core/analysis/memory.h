/*
 * analysis/memory.h — the memory rules: the width of an access against the symbol, the struc
 * field or the array element it touches.
 *
 * MEM001-MEM003: a data symbol plus a constant offset (no register in the address).
 * MEM004: a memory operand without size that NASM assembles as a byte.
 * MEM006/MEM007: a struc field named by the displacement (an offset inside the field
 * included), and an array stride proven by lea/imul/shl in the block that leads to the access.
 * MEM010: an index scaled in one register and the access made with another.
 * MEM011: a table indexed by a value loaded from other data (or decremented) never compared.
 * DIV001: a divisor that may be zero and is not tested.
 * The SIMD alignment (MEM008) is checked by the stack rules, which know RSP mod 16.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"

FindingList memory_check(const Program *program);
