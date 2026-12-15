/*
 * nasm/unit.h — the NASM compilation units of a project: each source and its flags.
 *
 * The same source can mean different things under different flags (-D picks %if branches,
 * -I decides which file an %include finds, -f sets __OUTPUT_FORMAT__), so every reader of a
 * source works on a unit, never on a bare file name.
 *
 * The preferred origin of units is the build's compile_commands.json: it holds the exact
 * command CMake runs for each source. The project's own settings (asmdbg.toml) add defines,
 * include folders and sources on top of it.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    NASM_UNIT_FROM_CONFIG,              /* listed in the project's settings */
    NASM_UNIT_FROM_COMPILE_COMMANDS,
} NasmUnitOrigin;

typedef struct {
    Str source;                 /* absolute path */
    Str cwd;                    /* where nasm runs; relative paths start here */
    Str format;                 /* -f: win64, elf64, bin, obj... */
    Vec defines;                /* Str: "NAME" or "NAME=VALUE", as in -D */
    Vec include_dirs;           /* Str: as in -I, a prefix NASM puts in front of the name */
    Str nasm;                   /* the nasm executable */
    NasmUnitOrigin origin;
    /* Flags that change only the assembly (debug -g/-F, optimization -O), not what the
       preprocessor sees. */
    Vec build_flags;            /* Str */
} NasmUnit;

/* An empty unit whose lists take memory from `arena`; the caller fills in the fields. */
void nasm_unit_init(NasmUnit *unit, Arena *arena);

/* The -I prefixes. NASM glues the prefix to the included name as it is, so a folder
   without a final slash gets one here. */
Vec nasm_unit_include_prefixes(Arena *arena, const NasmUnit *unit);         /* Str */

/* The arguments that decide what the preprocessor sees: -f, -D, -I. */
Vec nasm_unit_arguments(Arena *arena, const NasmUnit *unit);                /* Str */
