/*
 * analysis/liveness.h — REG001: a value written to a register and never read (liveness per
 * function, across functions).
 *
 * Live at a ret: rax, rdx, xmm0, xmm1, the callee-saved registers of the function's
 * convention, and whatever some caller reads after the call (an output a project function
 * leaves on purpose). At a call: what the callee reads (its C prototype, or the registers
 * live at the entry of the project function; an unknown or variadic callee reads every
 * argument register and rax). Tail calls, indirect jumps and functions whose address is
 * taken: everything live. Only instructions whose sole effect is writing the register are
 * reported (mov, lea, movzx, cvt..., movss...), so that a discarded result is not confused
 * with flags that are used.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"
#include "analysis/prototypes.h"

FindingList liveness_check(const Program *program, const Prototypes *prototypes);
