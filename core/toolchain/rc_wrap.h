/*
 * toolchain/rc_wrap.h — compiling a resource script (.rc) with windres even when a path has
 * spaces.
 *
 * windres runs the preprocessor through a shell without quoting: an -I "C:/My Projects/x/inc"
 * becomes two arguments and the build fails ("preprocessing failed"). The configure of
 * toolchain/cmake_build makes CMake compile resources through `asmdbg rcwrap`:
 *
 *     asmdbg rcwrap WINDRES [windres options] SOURCE.rc OUTPUT.obj
 *
 * With no spaces it only passes everything to windres. With spaces it preprocesses with the
 * gcc next to windres (arguments passed without a shell) and gives windres the preprocessed
 * file, running in the folder of the .rc so icons and bitmaps with relative paths are still
 * found. Folders that still have spaces reach windres in their short (8.3) form.
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

/* Compiles as described above; `arguments` are WINDRES and what follows it. What the tools
   printed goes to `output` and `problems` (their standard output and error), the exit code
   of the last one run to `exit_code`. False when a tool could not be started. */
[[nodiscard]] bool toolchain_rc_wrap(Arena *arena, const Str *arguments, size_t argument_count,
                                     Str *output, Str *problems, int *exit_code, Error *error);
