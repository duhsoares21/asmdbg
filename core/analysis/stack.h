/*
 * analysis/stack.h — the stack rules: alignment at calls (STK001, STK002), balance (STK003),
 * jumps into other functions (STK004), Win64 shadow space (STK005), writes over the return
 * address and below the stack pointer (STK007, STK008), aligned SIMD on the stack (MEM008),
 * and where the analysis cannot follow the stack (STK006).
 *
 * The model (from the catalog): e = RSP mod 16 at a function's entry (correct: 8). For each
 * context (function, e) the analysis walks the reachable instructions tracking
 *   - the depth: bytes pushed since the entry (or unknown),
 *   - the alignment: RSP mod 16 (or unknown); a callee entered at alignment r starts with
 *     e = (r - 8) mod 16,
 *   - the frame: depth and alignment saved in rbp by `mov rbp, rsp`,
 *   - the shadow space: bytes reserved by `sub rsp` since the last push, one count per
 *     pushed level.
 * Contexts spread through calls from the entry points; functions no call reaches start with
 * e = 8.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"

/* The findings of the stack rules, in the order the analysis found them. */
FindingList stack_check(const Program *program);
