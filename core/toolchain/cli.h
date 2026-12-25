/*
 * toolchain/cli.h — the command-line face of the toolchain: `tools`, `servers`, `rcwrap` and `new`.
 *
 *     asmdbg tools status [--json]
 *     asmdbg tools install [--only mingw|cmake|ninja|nasm]...
 *     asmdbg tools configure [ROOT] [--release]
 *     asmdbg tools build [ROOT] [--clean] [--release]
 *     asmdbg servers list [--json]
 *     asmdbg servers install KEY...
 *     asmdbg rcwrap WINDRES [windres options] SOURCE.rc OUTPUT
 *     asmdbg new NAME [--dir DIR] [--platform windows|linux|both] [--main asm|c]
 *                     [--wrapper] [--gui|--com|--exe] [--no-sample] [--platform-inc] [--git]
 *                     [--no-toml]
 *
 * `status` lists where each tool is and what is missing (exit code 1 when something is);
 * `install` downloads what is missing, or the packages given; `configure` and `build` run
 * CMake with the toolchain on the project in ROOT (the current folder by default), or the
 * NASM build of a DOS project. `servers` lists and downloads the language servers of the
 * Editor Mode (toolchain/language_servers). `rcwrap` is the resource rule the configure gives CMake
 * (toolchain/rc_wrap). `new` creates a project in DIR\NAME (toolchain/new_project) and lists
 * its files. `tf-nasm` and `tf-gcc` are the NASM and C rules of the TimeFlow recording
 * build and `timeflow build` makes that build in ROOT/build-timeflow (toolchain/timeflow_build):
 *
 *     asmdbg tf-nasm [--frame=FILE:LINE] NASM [nasm options] -o OBJECT SOURCE
 *     asmdbg tf-gcc [--frame=FILE:LINE] GCC [gcc options] -o OBJECT -c SOURCE
 *     asmdbg timeflow build [ROOT] [--frame FILE:LINE]
 *
 * Lines and exit codes are the Python version's (`asmdbg tools`, `asmdbg new`), the
 * UI reads them: 2 when the command could not run.
 */
#pragma once

#include "toolchain/timeflow_build.h"

/* Runs `tools ...`; argv[2] is the subcommand. Returns the exit code, or -1 when the
   arguments are wrong (main prints the usage). */
int toolchain_cli_tools(int argc, char **argv);

/* Runs `servers ...`; argv[2] is the subcommand. Same returns as toolchain_cli_tools. */
int toolchain_cli_servers(int argc, char **argv);

/* Runs `rcwrap WINDRES ...`; returns windres's exit code, 2 on wrong arguments. */
int toolchain_cli_rc_wrap(int argc, char **argv);

/* Runs `tf-nasm ...`; returns nasm's exit code, 2 when it could not run. */
int toolchain_cli_tf_nasm(int argc, char **argv);

/* Runs `tf-gcc ...`; returns gcc's exit code, 2 when it could not run. */
int toolchain_cli_tf_gcc(int argc, char **argv);

/* Runs `timeflow build ...`; returns the exit code, or -1 when the arguments are wrong.
   `units` lists the project's C units (only those are recorded); nullptr: all of them. */
int toolchain_cli_timeflow(int argc, char **argv, TimeflowUnitsFn *units);

/* Runs `new NAME ...`; returns the exit code, or -1 when the arguments are wrong. */
int toolchain_cli_new(int argc, char **argv);
