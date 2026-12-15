/*
 * analysis/sections.h — sections and the real assembly: SEC001, SEC002 and BLD001.
 *
 * SEC001: in COFF (win32/win64) NASM knows only .text, .data, .rdata, .bss, .pdata and
 * .xdata; any other name without an attribute (.rodata, .const, foo...) becomes an
 * executable CODE section.
 * SEC002: data that lands in .text because no section directive comes before it (the start
 * of the unit) or because it comes from an include that declares no section.
 * BLD001: assembles each unit as the build does (-g/-F flags included) and reports an error
 * or a crash of NASM. The `nasm -E` the rest of the analysis uses only preprocesses: assembly
 * errors and failures of the debug output (NASM 3 with -F cv8 crashes with 0xC0000005 on some
 * combinations of sections) would go unnoticed.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"

FindingList sections_check(const Program *program);
