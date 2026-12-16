/*
 * toolchain/toolset.h — the tools in use: where each one is, and what is missing.
 *
 * Every tool comes from asmdbg's own packages (toolchain/packages); nothing comes from PATH or
 * from another IDE, so the build does not change with what is installed on the machine. The
 * toolset is resolved again whenever it is needed: installing a package changes it.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/value.h"
#include "base/vec.h"
#include "toolchain/packages.h"

typedef enum : uint8_t {
    TOOL_GCC,
    TOOL_GDB,
    TOOL_CMAKE,
    TOOL_NINJA,
    TOOL_NASM,
    TOOL_COUNT,
} ToolId;

typedef struct {
    Str root;                                   /* the toolchain folder */
    Str paths[TOOL_COUNT];                      /* empty: the package is not installed */
    const ToolchainPackage *packages[TOOL_COUNT];
    Vec bin_dirs;                               /* Str: folders for PATH, without repeats */
} Toolset;

/* The name of a tool, as the status and the messages write it: "gcc". */
const char *toolset_tool_name(ToolId tool);

/* Finds the tools of TOOLCHAIN_PACKAGES installed in the toolchain folder. */
void toolset_resolve(Arena *arena, Toolset *toolset);

bool toolset_is_ready(const Toolset *toolset);

/* The missing tools, as "gcc, gdb" (empty when none is missing). */
Str toolset_missing_text(Arena *arena, const Toolset *toolset);

/* The keys (Str) of the packages that would bring the missing tools, without repeats. */
Vec toolset_missing_packages(Arena *arena, const Toolset *toolset);

/* What `asmdbg tools status --json` prints and the server's tools_status starts from: ready,
   missing, missing_packages, download_size, toolchain_dir, bin_dirs and one row per tool. */
Value *toolset_status(Arena *arena, const Toolset *toolset);

/* Puts the toolset's folders first on asmdbg's own PATH (without repeating them further on),
   so the programs it starts find the toolchain's DLLs and helper tools (gcc's as and ld). */
void toolset_put_on_path(Arena *arena, const Toolset *toolset);
