/*
 * analysis/hygiene.h — hygiene rules: declarations that point nowhere, names never used,
 * definitions that hide others and includes that copy code.
 *
 * HYG001 extern with no definition (asm global, C prototype or variable, known_externs);
 * HYG002 %define naming something undeclared; HYG003 extern never used; HYG004 global with
 * no label; HYG005 label without ':'; HYG006 data never referenced; HYG007 data only
 * written; HYG008 C function never called; HYG009 local label hiding another unit's global;
 * INC001 include without guard included twice; INC002 include that defines code or data,
 * included by several units.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"
#include "analysis/prototypes.h"

FindingList hygiene_check(const Program *program, const Prototypes *prototypes);
