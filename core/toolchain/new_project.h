/*
 * toolchain/new_project.h — creating a new project: the folder and the files that build it.
 *
 * The options are the wizard's check boxes; what to write in each file belongs to the
 * developer, so a project without the sample is truly blank (build settings and empty
 * sources already wired into the build, no code).
 *
 *   - CLI or GUI (SDL3): a CMake project for Windows (win64), Linux (elf64) or both, with every
 *     .asm and .c of src/ in the build (file(GLOB_RECURSE ... CONFIGURE_DEPENDS)). The main is
 *     in asm, or in C calling `asm_main`. The SysV wrapper makes the asm use SysV on both
 *     systems, calling C through `*_sysv` functions compiled only on Windows. The optional
 *     includes/platform.inc keeps what differs between the systems (the sample always has it).
 *     GUI links SDL3: on Windows the official MinGW package (pinned URL and SHA-256, the DLL
 *     copied next to the program), on Linux the system's, else the official source.
 *   - DOS .COM or .EXE (16 bits): no CMake and no C; asmdbg.toml marks the project and asmdbg
 *     assembles it (toolchain/dos_build).
 *   - Only C (NEW_PROJECT_ONLY_C): the CLI or GUI project without NASM. Phase C9 offers it in
 *     the wizard; until then the server and the command line accept only "asm" and "c" mains.
 *
 * The files are byte for byte those of the Python version (asmdbg/newproject.py), and so are
 * the messages.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    NEW_PROJECT_UNKNOWN_KIND,   /* text that names no kind: validation says so */
    NEW_PROJECT_CLI,
    NEW_PROJECT_GUI,
    NEW_PROJECT_DOS_COM,
    NEW_PROJECT_DOS_EXE,
} NewProjectKind;

typedef enum : uint8_t {
    NEW_PROJECT_UNKNOWN_LANGUAGE,
    NEW_PROJECT_MAIN_IN_ASM,
    NEW_PROJECT_MAIN_IN_C,      /* main.c calls asm_main in src/<name>.asm */
    NEW_PROJECT_ONLY_C,
} NewProjectLanguage;

typedef struct {
    Str name;
    Str location;               /* the parent folder: the project goes to location\name */
    bool has_windows;
    bool has_linux;
    bool has_unknown_platform;  /* a platform other than "windows" and "linux" was asked */
    NewProjectLanguage language;
    NewProjectKind kind;
    bool has_wrapper;
    bool has_sample;
    bool has_platform_inc;
    bool has_git;
    bool has_settings;          /* asmdbg.toml */
} NewProjectOptions;

/* The defaults of the wizard: both platforms, main in asm, CLI, sample and asmdbg.toml. */
NewProjectOptions new_project_defaults(Str name, Str location);

/* "cli", "gui", "com", "exe"; anything else is NEW_PROJECT_UNKNOWN_KIND. */
NewProjectKind new_project_kind_from_text(Str text);

/* "asm" and "c"; anything else is NEW_PROJECT_UNKNOWN_LANGUAGE. */
NewProjectLanguage new_project_main_from_text(Str text);

/* Adds "windows" or "linux"; any other text marks has_unknown_platform. */
void new_project_add_platform(NewProjectOptions *options, Str platform);

/* What the options turn into. A DOS project ignores platforms, main and wrapper; the wrapper
   only exists with Windows and asm; platform.inc only with asm, and always with the sample. */
bool new_project_is_dos(const NewProjectOptions *options);
bool new_project_has_asm(const NewProjectOptions *options);
bool new_project_uses_wrapper(const NewProjectOptions *options);
bool new_project_uses_platform_inc(const NewProjectOptions *options);

/* The project's folder, as Python's Path(location) / name prints it. */
Str new_project_root(Arena *arena, const NewProjectOptions *options);

/* What is wrong with the options, the problems joined by "; "; empty when nothing is. */
Str new_project_problems(Arena *arena, const NewProjectOptions *options);

typedef struct {
    Str path;                   /* relative to the project, with '/' */
    Str text;
} NewProjectFile;

/* The files of the project in the order they are written. */
Vec new_project_files(Arena *arena, const NewProjectOptions *options);    /* NewProjectFile */

typedef struct {
    Str root;
    Vec files;                  /* Str: the relative paths, sorted */
    Str main;                   /* the file the UI opens first */
    Vec notes;                  /* Str: what happened with git */
} NewProjectResult;

/* Creates the folder and its files, then runs `git init` when asked. Fails with the
   problems of the options, or when a file cannot be written. */
[[nodiscard]] bool new_project_create(Arena *arena, const NewProjectOptions *options,
                                      NewProjectResult *result, Error *error);
