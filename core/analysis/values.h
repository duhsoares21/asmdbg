/*
 * analysis/values.h — what each register holds along each function, and the rules that
 * need it: callee-saved registers not restored (ABI001, ABI004 for Win64 xmm), registers
 * read after a call destroyed them (ABI002), arguments of the wrong kind for the callee's
 * prototype (PRT001-PRT003), results tested with the wrong width (PRT004), and functions
 * whose result is used but that return without setting rax on some path (RET001).
 *
 * The analysis runs per function (no calling context), to a fixed point over its flow:
 * - each register holds a value: its value at the entry, a constant, the address or the
 *   contents of a symbol, the result of a call, an output left by a project function, the
 *   garbage a call left, or something unknown; plus where it was last set and, for
 *   callee-saved registers, where it was first changed;
 * - push and pop keep values in slots named by the stack depth (save and restore);
 * - a call destroys the caller-saved registers of the callee's convention (external) or the
 *   registers the project function really destroys (computed to a fixed point across
 *   functions); rax and xmm0 hold the result.
 * Types come from the C prototypes, from what symbols are seen to hold (an address passed
 * as T**, `mov [s], rax` after a call returning T*) or from [types]; a parameter of a
 * project function passed unchanged to a typed call takes that type (the finding then goes
 * to the callers of the project function).
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"
#include "analysis/prototypes.h"

/* The prototypes the analysis checks calls against: all of c_sources, and the declarations
   of the program's externs found in the headers of c_include_dirs. */
void values_load_prototypes(const Program *program, Prototypes *prototypes);

FindingList values_check(const Program *program, const Prototypes *prototypes);

/* What a register held before an instruction: how the value was made ("entry", "imm",
   "addr", "load", "ret", "out", "clob", "unk"; empty when the register was never set) and
   the instruction that made it, when there is one. The crash explanation uses it to say
   where a bad pointer came from. */
typedef struct {
    Str kind;
    bool has_site;
    size_t site_unit;
    size_t site_statement;
} ValueOrigin;

/* The value of the register `family` before `statement` of `unit`, in the first function
   (by unit and label) whose walk reached the statement. False when none did. A register the
   analysis does not track (REG_NONE) comes back with an empty kind. */
bool values_origin(const Program *program, const Prototypes *prototypes, size_t unit,
                   size_t statement, int family, ValueOrigin *origin);
