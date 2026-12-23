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
 *
 * C units (phase FX4a) go through the same kind of rule:
 *
 *     asmdbg tf-gcc [--frame=FILE:LINE] GCC [gcc options] -o OBJECT -c SOURCE
 *
 * which runs the same gcc command with -S -masm=intel (and -g) into OBJECT.tf.gcc.s,
 * instruments it (timeflow/gas_instrument) into OBJECT.tf.s, writes the unit for the static
 * analysis as OBJECT.tf.nasm (the TimeFlow facts read it) and assembles OBJECT.tf.s. A unit
 * that cannot be recorded (AT&T inline asm, -flto, text the assembler refuses) is compiled
 * as the rule asked, with a warning: the program still builds and its writes are unseen.
 * With --units=FILE (phase FX4b1) only the units FILE lists (the project's C sources, as
 * asmdbg reads the project) are recorded; any other C the build compiles, such as a library
 * built from source in the same tree (often into a DLL, which has no recorder to link),
 * is compiled as the rule asked, without a warning. The file is named after its content,
 * so a change of the list changes the rule and Ninja compiles the C units again.
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "timeflow/x64_instrument.h"
#include "toolchain/cmake_build.h"
#include "toolchain/toolset.h"

/* Lists the project's C units at `root` (main.c gives the server's: the project as asmdbg
   reads it). */
typedef bool TimeflowUnitsFn(Arena *arena, Str root, Vec *units);

/* Runs the rule above; `arguments` are what follows `tf-nasm`. What the tools printed goes
   to `output` and `problems`, nasm's exit code to `exit_code`; the counts of what was
   instrumented to `stats`. False when the arguments are wrong or a tool could not start. */
[[nodiscard]] bool toolchain_tf_nasm(Arena *arena, const Str *arguments, size_t argument_count,
                                     Str *output, Str *problems, int *exit_code,
                                     TfxStats *stats, Error *error);

/* The C rule above; `arguments` are what follows `tf-gcc`. Same results as tf-nasm. */
[[nodiscard]] bool toolchain_tf_gcc(Arena *arena, const Str *arguments, size_t argument_count,
                                    Str *output, Str *problems, int *exit_code,
                                    TfxStats *stats, Error *error);

typedef struct {
    Str root;                   /* the project folder, absolute */
    Str frame_file;             /* the frame marker (absolute); empty: none */
    int frame_line;
    Str asmdbg;                 /* the asmdbg executable the rule calls */
    /* The project's C units (Str, absolute): only these are recorded, the other C of the
       build (a library built from source with it) is compiled as it is. nullptr: every C
       unit (the project could not be read). */
    const Vec *c_units;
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
