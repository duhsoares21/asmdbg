/*
 * analysis/mnemonics.h — classes of instructions the rules ask about: conditional jumps,
 * returns, instructions that stop the processor.
 *
 * The rules keep many small lists of mnemonics ("instructions that do not write their first
 * operand"...). A list is a `const char *const[]` ending in nullptr, so it can be written as
 * a plain initializer next to the rule that uses it.
 */
#pragma once

#include "base/str.h"

/* Whether `mnemonic` is in `list`, which ends in nullptr. */
bool mnemonic_in(Str mnemonic, const char *const *list);

/* jcc, jcxz/jecxz/jrcxz, loop and its variants, xbegin: may jump, may go on. */
bool mnemonic_is_conditional_jump(Str mnemonic);

/* ret and its variants, iret, sysret, sysexit. */
bool mnemonic_is_return(Str mnemonic);

/* ud0, ud1, ud2, hlt: execution does not go on to the next instruction. */
bool mnemonic_is_stop(Str mnemonic);

/* Whether execution can go on to the next instruction: not a return, a stop or a jmp. */
bool mnemonic_falls_through(Str mnemonic);
