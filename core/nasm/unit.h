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
#include "nasm/overlay.h"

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
    /* Editor text that every reader of the unit's files sees instead of the file; nullptr:
       none. */
    const NasmOverlay *overlay;
} NasmUnit;

/* An empty unit whose lists take memory from `arena`; the caller fills in the fields. */
void nasm_unit_init(NasmUnit *unit, Arena *arena);

/* The -I prefixes. NASM glues the prefix to the included name as it is, so a folder
   without a final slash gets one here. */
Vec nasm_unit_include_prefixes(Arena *arena, const NasmUnit *unit);         /* Str */

/* The arguments that decide what the preprocessor sees: -f, -D, -I. */
Vec nasm_unit_arguments(Arena *arena, const NasmUnit *unit);                /* Str */

/* Splits a command line the way the started program sees its arguments (the rules of
   Windows' CommandLineToArgvW: quotes group, backslashes are literal unless they come
   before a quote). */
Vec nasm_split_command(Arena *arena, Str command);                         /* Str */

/* What a nasm command line says. Absent values stay empty. */
typedef struct {
    Str nasm;                   /* argv[0] */
    Str format;                 /* -f FORMAT or -fFORMAT */
    Vec defines;                /* Str: -D / -d, joined or separate */
    Vec include_dirs;           /* Str: -I / -i, joined or separate */
    Vec build_flags;            /* Str: -g, -O..., -F (always written joined: "-Fcv8") */
} NasmCommandFlags;

/* Reads the flags of a nasm command; `arguments` holds Str, the program first. */
NasmCommandFlags nasm_parse_command(Arena *arena, const Vec *arguments);

/* The units of compile_commands.json in `build_dir`: only .asm and .nasm sources, other
   languages of the same build are skipped. Sources come back as full paths. Fails when the
   file is missing or is not the expected JSON. */
[[nodiscard]] bool nasm_read_compile_commands(Arena *arena, Str build_dir, Vec *units,
                                              Error *error);          /* NasmUnit */

/* The part of a project's settings that decides its units. The caller reads the settings
   file and resolves source globs and folders to full paths. */
typedef struct {
    Str root;                   /* the project folder */
    Str cwd;                    /* where nasm runs for listed sources; empty: root */
    Str build_dir;              /* empty: no compile_commands.json */
    Vec sources;                /* Str, full paths */
    Vec defines;                /* Str */
    Vec include_dirs;           /* Str */
    Vec nasm_flags;             /* Str: extra build flags */
    Str format;                 /* for listed sources */
    Str nasm;                   /* the configured nasm; empty: none */
    Str toolchain_nasm;         /* asmdbg's own nasm, used when nothing else is found */
    const NasmOverlay *overlay; /* given to every unit; nullptr: none */
    bool allows_no_units;       /* a project only in C: no .asm at all is not a mistake */
} NasmProjectSources;

/* The units of a project: those of compile_commands.json, with the settings' defines,
   include folders and flags added, then each listed source not already there. The nasm of
   a unit is the configured one, else the build's, if it exists or is on PATH; else the
   toolchain's. Fails when no nasm is found, or when there is no source at all and the project
   does not allow it (an empty check would look like a clean program). */
[[nodiscard]] bool nasm_load_units(Arena *arena, const NasmProjectSources *project, Vec *units,
                                   Error *error);                     /* NasmUnit */
