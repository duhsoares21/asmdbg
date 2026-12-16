/*
 * nasm/reserved.h — the words NASM does not accept as a label name without a '$' in front.
 *
 * The list is NASM 3.02's appendix F (instructions, registers, directives, sizes, prefixes),
 * kept as data in reserved.txt and built into the executable. Completion offers the
 * instructions from it, and the generated call examples of the documentation put '$' before a
 * label that would clash with one of these words. TODO(C8): asmdbg/docs keeps the same file
 * for the Python version until it is retired.
 */
#pragma once

#include "base/str.h"

/* The list as written in reserved.txt: one lower-case word a line, '#' starts a comment line. */
Str nasm_reserved_list(void);

/* Whether `word`, in any case, is in the list. */
bool nasm_is_reserved(Str word);
