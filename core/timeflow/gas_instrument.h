/*
 * timeflow/gas_instrument.h — the TimeFlow instrumentation of a C unit (phase FX4a).
 *
 * gcc compiles the unit to assembly (`-S -masm=intel`, with -g so every instruction has its
 * `.loc` source line); this module adds the same records and the same .tfmap entries as the
 * NASM instrumenter (timeflow/x64_emit.h) to that text, which GNU as then assembles. Every
 * directive gcc wrote (unwind data, debug information, sections) is kept as it is; only
 * instructions get code around them. Instructions are read by rewriting them in NASM syntax
 * (timeflow/gas_text.h) and classifying them as in a NASM unit.
 *
 * It also writes the unit as NASM text for the static analysis (the TimeFlow facts:
 * analysis/facts.h): the same instructions in the same order, each under a %line with its
 * C source line, the code and data labels, and the data with their sizes. Facts and
 * instructions meet by source place, so every instruction the map lists has exactly one
 * statement there.
 *
 * Inline assembly (between gcc's /APP and /NO_APP; #APP and #NO_APP on other targets) is
 * kept as it is and not recorded (its writes are unseen). The rule in
 * toolchain/timeflow_build.h compiles a unit with AT&T inline asm without recording.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "timeflow/x64_instrument.h"

typedef struct {
    Str assembly;               /* the instrumented text for GNU as */
    Str analysis;               /* the unit as NASM text for the analysis */
} TfxGasOutput;

/* Instruments `text` (gcc's assembly of `source`). Never fails: what it cannot read it
   leaves as it was and counts as unseen. */
TfxGasOutput tfx_instrument_gas(Arena *arena, Str text, Str source, const TfxOptions *options,
                                TfxStats *stats);
