/*
 * analysis/cfg.h — control flow rules: falling off the end of the code (CFG001), into the
 * next function (CFG002), unreachable code (CFG003) and jumps to the next instruction
 * (CFG004).
 *
 * Reachability is global: from the entry of every function and from every code label whose
 * address is used other than by jmp/jcc/call (tables, lea, mov of an address), following
 * fall-through, direct jumps and calls. A call to a function that does not return (exit,
 * abort, ExitProcess...) ends the path.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"

/* Whether execution does not go on to the next instruction: ret, stop, jmp, or a call to an
   external function that does not return. */
bool cfg_is_terminator(const Program *program, size_t unit, const NasmOperation *instruction);

/* The first instruction of every code label whose address is used as data: [unit][statement]
   is true for those. */
bool **cfg_address_taken(const Program *program);

/* The instructions some path reaches: [unit][statement]. */
bool **cfg_reachable(const Program *program);

FindingList cfg_check(const Program *program);
