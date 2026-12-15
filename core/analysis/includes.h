/*
 * analysis/includes.h — rules about %include: INC001 (a file without guard included twice
 * by one unit: its strucs, equs and macros are defined twice) and INC002 (a file that defines
 * code or data, included by several units: each gets a copy of its own).
 *
 * They belong to the hygiene family, which runs them between HYG008 and HYG009.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"

/* Adds the INC001 and INC002 findings to `findings`. */
void includes_check(const Program *program, FindingList *findings);
