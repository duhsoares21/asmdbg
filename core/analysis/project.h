/*
 * analysis/project.h — a project's settings: the asmdbg.toml file.
 *
 * The settings say where the sources are (a build's compile_commands.json, or a list with
 * patterns), how NASM sees them (defines, include folders, format, flags), where the analysis
 * starts (entry points), which calling convention each call uses, the C sources whose
 * prototypes the calls are checked against, and which findings to suppress. They also hold
 * how to run the program (executable, arguments, folder), which the debugger uses.
 *
 * Two files next to the project, written by the UI, are read along with it:
 *   .asmdbg/suppress.toml  suppressions made in the UI, joined to the [suppress] table;
 *   .asmdbg/run.toml       arguments, folder and build type edited in the UI, which win over
 *                          those of asmdbg.toml.
 *
 * Relative paths start at the project root (by default, the folder of asmdbg.toml); every
 * path is made absolute when read. Everything lives in the arena given to the reader.
 */
#pragma once

#include "analysis/abi.h"
#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/value.h"
#include "base/vec.h"
#include "nasm/unit.h"

typedef enum : uint8_t {
    PROJECT_X86_64,             /* the default */
    PROJECT_DOS_COM,            /* "com": a 16-bit .COM, assembled with -f bin */
    PROJECT_DOS_EXE,            /* "exe": a 16-bit .EXE, -f obj and asmdbg's OMF linker */
} ProjectTarget;

typedef struct {
    Str pattern;                /* a glob over the called name: "*_sysv" */
    const Abi *abi;
} ProjectAbiRule;

/* One entry of [suppress]: "file:target" = "ID" or "ID1,ID2". */
typedef struct {
    Str key;
    Str ids;
} ProjectSuppression;

/* The IDs of a [suppress] value "A, B,C": trimmed, empty items left out. */
Vec project_split_ids(Arena *arena, Str ids);                       /* Str */

/* A symbol and the C type of what it holds, from [types]. */
typedef struct {
    Str symbol;
    Str type;
} ProjectType;

typedef struct {
    Str root;
    Str build_dir;              /* empty: no compile_commands.json */
    Vec sources;                /* Str: absolute paths, patterns already expanded */
    Vec defines;                /* Str */
    Vec include_dirs;           /* Str */
    Vec entry_points;           /* Str: ["main"] unless the settings say otherwise */
    const Abi *default_abi;     /* of external calls with no rule */
    const Abi *internal_abi;    /* of the project's own asm functions */
    Vec abi_rules;              /* ProjectAbiRule */
    Vec c_sources;              /* Str */
    Vec c_include_dirs;         /* Str */
    Vec known_externs;          /* Str: names or globs of library symbols */
    Vec types;                  /* ProjectType */
    Vec suppress;               /* ProjectSuppression: asmdbg.toml and the UI's, joined */
    Vec suppress_config;        /* ProjectSuppression: only asmdbg.toml's (read-only in the UI) */
    Vec suppress_local;         /* ProjectSuppression: only .asmdbg/suppress.toml's */
    Str format;                 /* nasm -f for listed sources; empty: from the target and ABI */
    Str nasm;                   /* the nasm to use; empty: the build's, or one found */
    Vec nasm_flags;             /* Str: the build's assembly flags, such as -g -Fcv8 */
    Str cwd;                    /* where nasm runs for listed sources; empty: the root */
    Str program;                /* the executable to debug; empty: none */
    Vec args;                   /* Str: its arguments */
    Str workdir;                /* its working folder; empty: the executable's */
    Str build_type;             /* "Debug" or "Release" */
    ProjectTarget target;
    Str output;                 /* DOS: the program the build writes; empty: none */
    /* Unsaved editor text to analyse instead of the files (set by the server for one
       check); nullptr: none. */
    const NasmOverlay *overlay;
} Project;

/* Reads the settings from a parsed asmdbg.toml (or the same tree from JSON), with relative
   paths starting at `root`. Also reads the two files of .asmdbg/ under `root`. Fails on an
   unknown calling convention or target, a value of the wrong type, or an unreadable file. */
[[nodiscard]] bool project_from_value(Arena *arena, const Value *settings, Str root,
                                      Project *project, Error *error);

/* Reads asmdbg.toml at `path`; `root` empty means the folder the file is in. */
[[nodiscard]] bool project_load(Arena *arena, Str path, Str root, Project *project,
                                Error *error);

bool project_is_dos(const Project *project);

/* The -f of listed sources: the setting, or bin/obj for DOS, or win64/elf64 by the
   default calling convention. */
Str project_nasm_format(const Project *project);

/* The calling convention of a call to `name`: for one of the project's own functions
   (`is_internal`), an [[abi_rule]] that matches it or the internal convention; for anything
   else, a matching rule or the default. `name` may be empty (an indirect call). */
const Abi *project_abi_of(const Project *project, Str name, bool is_internal);

/* Whether the project may be only C (phase C9): C sources and no NASM source listed. Its
   units then come only from the build's compile_commands.json, and none at all is fine: the
   project builds and debugs, and its check finds nothing, since the rules read assembly. */
bool project_allows_no_asm(const Project *project);

/* The part of the settings that decides the NASM units, for nasm_load_units. `toolchain_nasm`
   is asmdbg's own nasm, the last resort when none is configured or found. */
NasmProjectSources project_sources(const Project *project, Str toolchain_nasm);
