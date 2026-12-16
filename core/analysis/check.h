/*
 * analysis/check.h — the whole static analysis of a project: every family of rules, then
 * the [suppress] table and the order of the report.
 *
 * x86-64 projects get every family. DOS projects (.COM and .EXE, 16 bits) get the DOS rules,
 * hygiene and BLD001 only: the stack, ABI, flow and memory rules describe x86-64 (16-byte
 * alignment, shadow space, Win64/SysV), and SEC001/SEC002 speak of the sections of a
 * win64/elf64 object, while a .COM is a raw image where data next to code is normal.
 */
#pragma once

#include "analysis/c_compiler.h"
#include "analysis/project.h"
#include "base/arena.h"
#include "base/error.h"
#include "base/vec.h"

/* The findings (Finding *) sorted by file, line and rule. Suppressed findings are dropped,
   unless `keep_suppressed`: then they stay, with Finding.suppressed set to the key that
   caught them. Fails when the units cannot be loaded or [suppress] is invalid. The C sources
   of an x86-64 project are checked by `c_compiler` (nullptr: not checked). */
[[nodiscard]] bool check_project(Arena *arena, const Project *project, Str toolchain_nasm,
                                 const CCompiler *c_compiler, bool keep_suppressed,
                                 Vec *findings, Error *error);
