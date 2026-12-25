/*
 * base/app_folder.h — the folder where asmdbg keeps what is the user's: the toolchain, the
 * documentation, the language servers (the UI keeps its settings and recordings there too).
 *
 * It is %LOCALAPPDATA%\asmdbg, except inside an MSIX package (the Microsoft Store): there
 * Windows quietly sends a new folder in %LOCALAPPDATA% to a private place of the package, and
 * programs outside the package (cmake, gcc, gdb) do not find it by the usual path. So a
 * packaged asmdbg uses the private place by its real path, which everyone sees
 * (docs/msix/MEDICAO.md). ui/AsmdbgUI/AppFolder.cs follows the same rule.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"

/* The folder, which may not exist yet. */
Str app_folder(Arena *arena);

/* The same for a given %LOCALAPPDATA% and package family name (empty: not packaged). */
Str app_folder_in(Arena *arena, Str local, Str package_family);
