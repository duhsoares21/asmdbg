/*
 * toolchain/cmake_build.h — configuring and building a CMake project with asmdbg's tools.
 *
 * The build folder is cmake-build-debug (cmake-build-release for Release), the one an IDE
 * would use. When that folder is already configured with other tools (by an IDE, with its own
 * compiler), asmdbg leaves it alone and uses cmake-build-asmdbg (-release) instead, so neither
 * reconfigures the other's folder.
 *
 * Resource scripts (.rc) are compiled through asmdbg's own `rcwrap` command (toolchain/rc_wrap)
 * because windres breaks include paths that have spaces. The configure writes that rule into
 * asmdbg-rules.cmake in the build folder; when the rule names another asmdbg executable (an
 * older installation, or the Python version), the build configures the folder again so the
 * rule points at the running one.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "toolchain/toolset.h"

/* Receives each line the tools print, without its line break. */
typedef void ToolchainOutput(void *context, Str line);

typedef struct {
    Str root;                   /* the project folder, absolute */
    Str build_type;             /* "Debug" or "Release" */
    Str rc_wrapper;             /* the asmdbg executable whose `rcwrap` compiles .rc files */
    ToolchainOutput *output;
    void *context;
    /* A build folder of its own (the TimeFlow recording build): configured on every build,
       with these -D options added. Empty: the usual folder. */
    Str folder;
    const Str *definitions;
    size_t definition_count;
} CmakeProject;

/* Whether `root` has a CMakeLists.txt. */
bool cmake_has_lists(Arena *arena, Str root);

/* The build folder for `build_type`, and whether it is already configured with these tools
   and this configuration (a configure that failed halfway does not count). */
Str cmake_build_folder(Arena *arena, Str root, const Toolset *toolset, Str build_type,
                       bool *is_configured);

/* Runs the CMake configure (Ninja, the toolset's compilers) into the build folder, which
   goes to `build_folder`. */
[[nodiscard]] bool cmake_configure(Arena *arena, const Toolset *toolset,
                                   const CmakeProject *project, Str *build_folder,
                                   Error *error);

/* Configures when needed, then builds. With `clean` the build folder is deleted first and
   configured from nothing, so no cache, generated rule or old output survives. */
[[nodiscard]] bool cmake_build(Arena *arena, const Toolset *toolset, const CmakeProject *project,
                               bool clean, Str *build_folder, Error *error);

