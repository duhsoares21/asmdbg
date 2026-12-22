/*
 * toolchain/timeflow_build.h — the recording build of an x86-64 project for TimeFlow (phase
 * FX3a): the same CMake project, built in <root>/build-timeflow with every NASM unit
 * instrumented (timeflow/x64_instrument) and the recorder runtime linked in
 * (timeflow/target/tf_runtime.c). The normal build folders are never touched.
 *
 * The configure gives CMake a NASM rule that goes through asmdbg:
 *
 *     asmdbg tf-nasm [--frame=FILE:LINE] NASM [nasm options] -o OBJECT SOURCE
 *
 * which runs `nasm -E` with the unit's own options (so the dependency file CMake asks for
 * is still written), instruments the preprocessed text, writes it next to the object as
 * OBJECT.tf.asm and assembles that into OBJECT. The frame marker is part of the rule, so
 * changing it rebuilds every unit (Ninja sees a new command).
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "timeflow/x64_instrument.h"
#include "toolchain/cmake_build.h"
#include "toolchain/toolset.h"

/* Runs the rule above; `arguments` are what follows `tf-nasm`. What the tools printed goes
   to `output` and `problems`, nasm's exit code to `exit_code`; the counts of what was
   instrumented to `stats`. False when the arguments are wrong or a tool could not start. */
[[nodiscard]] bool toolchain_tf_nasm(Arena *arena, const Str *arguments, size_t argument_count,
                                     Str *output, Str *problems, int *exit_code,
                                     TfxStats *stats, Error *error);

typedef struct {
    Str root;                   /* the project folder, absolute */
    Str frame_file;             /* the frame marker (absolute); empty: none */
    int frame_line;
    Str asmdbg;                 /* the asmdbg executable the rule calls */
    ToolchainOutput *output;
    void *context;
} TimeflowBuild;

/* The recording build folder of `root`. */
Str toolchain_timeflow_folder(Arena *arena, Str root);

/* Writes and compiles the runtime, configures and builds; the recording executable goes to
   `program`. */
[[nodiscard]] bool toolchain_timeflow_build(Arena *arena, const Toolset *toolset,
                                            const TimeflowBuild *build, Str *program,
                                            Error *error);
