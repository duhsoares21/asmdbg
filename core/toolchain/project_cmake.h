/*
 * toolchain/project_cmake.h — the CMakeLists.txt of a new CLI or GUI project.
 *
 * NASM's object format is chosen before project() (win64 on a Windows host, elf64 elsewhere),
 * every .asm and .c of src/ enters the build through file(GLOB_RECURSE ... CONFIGURE_DEPENDS),
 * and the program links through gcc, so the C runtime calls main even in an asm-only project.
 * Each platform adds its options: -DWIN32 (and the SysV wrapper) on Windows; DWARF and a
 * non-executable stack on Linux. A project made for one platform stops CMake on the other.
 * GUI projects fetch SDL3 with a pinned version and SHA-256.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "toolchain/new_project.h"

Str project_cmake_lists(Arena *arena, const NewProjectOptions *options);
