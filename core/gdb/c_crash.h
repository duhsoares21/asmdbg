/*
 * gdb/c_crash.h — the C side of a crash explanation (phase C10c).
 *
 * When the program stopped in the project's C, or inside a library function (a DLL) that the
 * project's C called, gdb/explain asks this module for what the C knows: the C line and its
 * text, the values of the variables named on it, and the pointers that line uses. Each
 * pointer the line dereferences (`p->x`, `a[i]` through a pointer, `*p`) is evaluated in the
 * frame of that line, so the explanation can name the one that is NULL or points to memory
 * that cannot be read; inside a library, a NULL passed on the line is named instead. A few
 * causes are told apart from the signal and the stack: abort() (a failed assert, with its
 * message from the program's output), an integer division by zero (SIGFPE), and a recursion
 * deep enough to overflow the stack.
 *
 * Nothing is added when the first frame of the program is asm (gdb/explain already explains
 * that) or the frame has no C line. The text is Portuguese and ASCII, as the rest of the
 * explanation.
 */
#pragma once

#include "base/arena.h"
#include "gdb/explain.h"
#include "gdb/session.h"

/* A function that appears this many times in the stack is a runaway recursion. */
constexpr int GDB_RECURSION_FRAMES = 16;

/* Adds the C lines to `explanation` (its frames already read) and may refine its cause:
   "abort", "division-by-zero" or "stack-overflow". */
void gdb_explain_c(GdbSession *session, Arena *arena, const GdbStop *stop,
                   GdbExplanation *explanation);
