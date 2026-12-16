/*
 * toolchain/dos_build.h — building a DOS program (target = "com" or "exe" in asmdbg.toml):
 * only NASM, no CMake.
 *
 * .COM: `nasm -f bin -o OUTPUT SOURCES[0]` with the project's -I and -D. A .COM is the raw
 * image DOS loads at CS:0100h, so the source starts with `org 100h`.
 *
 * .EXE: each source becomes an OMF object (`nasm -f obj` into build\obj\) and asmdbg's linker
 * (dos/omf) links the objects, in the order of `sources`, into an MZ program with a .map next
 * to it. Both run and debug on asmdbg's 8086 emulator.
 *
 * The lines it prints are the ones asmdbg/toolchain/combuild.py prints.
 */
#pragma once

#include "analysis/project.h"
#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "toolchain/cmake_build.h"

/* The program the build writes: `output` from the settings, or build\<first source>.com
   (.exe) under the project. Empty when the project lists no sources. */
Str toolchain_dos_output(Arena *arena, const Project *project);

/* Builds the DOS project with `nasm` (from scratch with `clean`). NASM's and the linker's
   messages go to `output`; `exit_code` is NASM's on a failed assembly, 1 on a failed link and
   0 on success. False (with `error`) when the settings cannot be built: no sources, or nasm
   could not be started. */
[[nodiscard]] bool toolchain_dos_build(Arena *arena, const Project *project, Str nasm,
                                       bool clean, ToolchainOutput *output, void *context,
                                       int *exit_code, Error *error);
