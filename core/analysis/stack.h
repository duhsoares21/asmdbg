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

/* The depth of the stack before an instruction (bytes pushed since its function's entry),
   as every context that reached it agreed. The debugger uses it to find return addresses
   in functions that have no unwind information. */
typedef struct {
    bool is_reached;            /* some context reached the instruction */
    bool is_known;              /* all of them knew the depth, and it was the same */
    int64_t bytes;
} StackDepth;

typedef struct {
    FindingList findings;       /* in the order the analysis found them */
    StackDepth **depths;        /* [unit][statement] */
} StackModel;

/* Runs the stack analysis: its findings and the depth before each instruction. */
StackModel stack_analyze(const Program *program);

/* The findings of the stack rules (stack_analyze without the depths). */
FindingList stack_check(const Program *program);
