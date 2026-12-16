/*
 * toolchain/cli.h — the command-line face of the toolchain: `tools`, `rcwrap` and `new`.
 *
 *     asmdbg-core tools status [--json]
 *     asmdbg-core tools install [--only mingw|cmake|ninja|nasm]...
 *     asmdbg-core tools configure [ROOT] [--release]
 *     asmdbg-core tools build [ROOT] [--clean] [--release]
 *     asmdbg-core rcwrap WINDRES [windres options] SOURCE.rc OUTPUT
 *     asmdbg-core new NAME [--dir DIR] [--platform windows|linux|both] [--main asm|c]
 *                     [--wrapper] [--gui|--com|--exe] [--no-sample] [--platform-inc] [--git]
 *                     [--no-toml]
 *
 * `status` lists where each tool is and what is missing (exit code 1 when something is);
 * `install` downloads what is missing, or the packages given; `configure` and `build` run
 * CMake with the toolchain on the project in ROOT (the current folder by default), or the
 * NASM build of a DOS project. `rcwrap` is the resource rule the configure gives CMake
 * (toolchain/rc_wrap). `new` creates a project in DIR\NAME (toolchain/new_project) and lists
 * its files. Lines and exit codes are the Python version's (`asmdbg tools`, `asmdbg new`), the
 * UI reads them: 2 when the command could not run.
 */
#pragma once

/* Runs `tools ...`; argv[2] is the subcommand. Returns the exit code, or -1 when the
   arguments are wrong (main prints the usage). */
int toolchain_cli_tools(int argc, char **argv);

/* Runs `rcwrap WINDRES ...`; returns windres's exit code, 2 on wrong arguments. */
int toolchain_cli_rc_wrap(int argc, char **argv);

/* Runs `new NAME ...`; returns the exit code, or -1 when the arguments are wrong. */
int toolchain_cli_new(int argc, char **argv);
