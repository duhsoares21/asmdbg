/*
 * analysis/flow.h — the flag rules and the direction flag, and the successors of an
 * instruction inside its function (which the liveness and resource rules also walk).
 *
 * FLAGS001: a CMP/TEST whose flags were not used yet is overwritten by another instruction
 * that writes flags before a Jcc. Once a Jcc, setcc, cmovcc or adc used the comparison, a new
 * flag write is deliberate (cmp; je; ...; dec ecx; jnz .loop) and is not a finding. inc and
 * dec keep CF: a Jcc that tests only CF (jc, jb, jae...) still uses the comparison.
 *
 * FLAGS002: the combinations of (CF, ZF, SF, OF, PF) possible after the last flag writer,
 * narrowed by the Jcc already decided on the way. A Jcc whose taken (or not taken) side is
 * empty on every path has a decided result.
 *
 * ABI003: DF set (std without cld) at a call, a return or a tail call. popf and iret leave DF
 * unknown (no finding); after a call DF is clear (the ABI guarantees it on return).
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"

/* The successors of the instruction at `statement` inside `function`: the next instruction
   when it falls through, and the target of a jump in the same unit, except a jump into
   another function (a tail call). Returns how many (0 to 2). */
int flow_successors(const Program *program, const Function *function, size_t unit,
                    size_t statement, const NasmOperation *instruction, size_t successors[2]);

FindingList flow_check_flags(const Program *program);               /* FLAGS001 */
FindingList flow_check_decided_branches(const Program *program);    /* FLAGS002 */
FindingList flow_check_direction_flag(const Program *program);      /* ABI003 */
