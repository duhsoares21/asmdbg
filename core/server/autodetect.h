/*
 * server/autodetect.h — a project found in a folder, when the UI opens a folder.
 *
 * An asmdbg.toml in the folder wins: the folder is its root. Without one, the settings are
 * worked out from what the folder holds, as a CMake project usually lays it out:
 *   - the .asm/.nasm sources, the folders with .inc files, the .c sources (skipping .git,
 *     build folders, external/...);
 *   - a cmake-build-* folder whose compile_commands.json lists every .asm is the build to
 *     read; otherwise the sources are listed, with WIN32 defined when the CMakeLists uses
 *     it and the debug flags the CMakeLists passes to NASM (BLD001 must assemble with them);
 *   - C wrappers marked sysv_abi make the internal convention SysV, with a rule for *_sysv
 *     and for each sysv_abi function without the suffix; main keeps the platform's;
 *   - common C library functions, and the functions of libraries the CMakeLists links
 *     (SDL3 -> SDL_*), are known externs: they live in a .lib, not in the project.
 * The newest executable of the first build folder (cmake-build-debug first) is the program.
 *
 * The notes say what was decided, for the UI's output panel. Everything lives in the arena.
 */
#pragma once

#include "analysis/project.h"
#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    Str root;                   /* the folder, absolute */
    Str config;                 /* the folder's asmdbg.toml; empty: worked out */
    Str program;                /* empty: no executable found */
    Vec notes;                  /* Str */
    Value *settings;            /* worked out: the settings as an asmdbg.toml tree */
    Project project;            /* worked out: the settings read (only without `config`) */
} AutodetectResult;

/* Looks at `folder`. With `config` set the caller loads that file; otherwise `project` holds
   the settings worked out. Fails only when those cannot be read back (a file of .asmdbg/
   that cannot be read). */
[[nodiscard]] bool autodetect_folder(Arena *arena, Str folder, AutodetectResult *result,
                                     Error *error);
