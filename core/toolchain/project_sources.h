/*
 * toolchain/project_sources.h — the sources of a new CLI or GUI project: the sample in asm
 * or C, includes/platform.inc, includes/sdl.inc and the SysV wrappers.
 *
 * The asm samples print a line with puts (CLI) or open a blank window with the SDL calls it
 * needs (GUI). Without the wrapper the asm uses the platform's ABI through the macros of
 * platform.inc (ARG1..ARG4, SHADOW, SET_ARG5/6); with it the asm is SysV on both systems
 * and, on Windows, calls C through the `*_sysv` functions of wrapper/wrapper_sysv.c, while
 * an asm main saves what Win64 asks the called function to preserve (SYSV_BRIDGE_ENTER).
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"
#include "base/str.h"
#include "toolchain/new_project.h"

/* An SDL function the GUI sample calls, with its C signature for the wrapper. */
typedef struct {
    const char *result;
    const char *name;
    const char *parameters;
    const char *arguments;
} ProjectSdlFunction;

/* In the order of the sample's loop. */
extern const ProjectSdlFunction PROJECT_SDL_FUNCTIONS[];
extern const size_t PROJECT_SDL_FUNCTION_COUNT;

Str project_platform_inc(Arena *arena, const NewProjectOptions *options);

/* The sample's .asm: main, or asm_main when the main is in C. */
Str project_sample_asm(Arena *arena, const NewProjectOptions *options);

/* The sample's main.c: the call to asm_main, or the whole program without asm. */
Str project_sample_main_c(Arena *arena, const NewProjectOptions *options);

/* wrapper/wrapper_sysv.c of the sample: puts (CLI) or the SDL functions (GUI). */
Str project_sample_wrapper(Arena *arena, const NewProjectOptions *options);

Str project_sdl_inc(Arena *arena, const NewProjectOptions *options);
