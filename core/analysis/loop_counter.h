/*
 * analysis/loop_counter.h — LOOP001: a loop counter kept in memory that reaches its loop
 * with what another pass left in it.
 *
 *     setup:                              the first call finds count = 0 (.bss) and works;
 *     .next: cmp dword [count], TOTAL     after play has counted with the same variable, the
 *            jge .done                    loop starts at TOTAL and does nothing.
 *            ...
 *            inc dword [count]
 *            jmp .next
 *
 * The rule asks for all of this (docs/timeflow/MEDICAO5.md has the measurements behind it):
 * - the variable is a pure counter: every instruction that computes it from itself is inside
 *   a loop that it controls;
 * - it can reach the head of the loop with the value the function was entered with;
 * - the loop, and the one that left the value, end only by testing the counter: a loop with
 *   another way out may stop halfway on purpose and go on later (a cursor over a text);
 * - two paths from the entry point (analysis/loop_paths.h) bring values that exclude each
 *   other: a constant (the initial value or a reset) and a leftover of counting.
 * Projects whose entry point is not in assembly are not checked.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"

FindingList loop_counter_check(const Program *program);
