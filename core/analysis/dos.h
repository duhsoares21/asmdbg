/*
 * analysis/dos.h — the rules of DOS .COM and .EXE programs: DOS001-DOS006.
 *
 * An abstract interpretation of 16-bit code along each path inside each routine:
 *
 *   - constant values of AX..BP (a number, the address of a symbol, or the program's
 *     segment);
 *   - the state of AH (a constant, set to an unknown value, a parameter from the caller, or
 *     destroyed by an instruction);
 *   - the stack depth in bytes since the routine's entry (push/pop/pusha/sub sp/enter/leave);
 *   - DS/ES/SS (the program's segment, a constant or unknown) and a symbolic stack for
 *     push/pop.
 *
 * The program starts at the first instruction of the image (CS:0100h) with DS = ES = SS =
 * the program's segment and no function in AH. Other routines (call targets, globals and
 * orphan code the main path does not reach) start with AH and the segments unknown: nothing
 * is reported because of them alone. Only proven errors are reported: an unknown value never
 * gives a finding.
 *
 * In an .EXE the program starts at the label ..start (of any unit) with DS = ES = the PSP:
 * reaching a variable or printing with DS still at the PSP is DOS005; `ret` in the main
 * program and int 20h / int 21h function 00h (which end the program only when CS = PSP, as
 * in a .COM) are DOS004.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"

FindingList dos_check(const Program *program, bool is_exe);
