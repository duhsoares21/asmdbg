/*
 * dos/kernel.h — the DOS functions of INT 21h: console input and output, files through
 * handles, memory blocks, vectors, date and time, and program exit.
 *
 * Files are host files under the machine's current folder (C:\ is that folder). Handles
 * 0-4 are the standard devices: 0 reads typed lines, 1 and 2 write to the screen, 3 and 4
 * (AUX, PRN) swallow output. A handler returns false when execution must stop.
 */
#pragma once

#include "dos/machine.h"

[[nodiscard]] bool dos_kernel_int21(DosMachine *machine);

/* Writes a character to the DOS console: TAB expands to the next multiple of 8 columns. */
void dos_kernel_console_out(DosMachine *machine, uint8_t c);

/* INT 20h and INT 21h/00h find the PSP through the caller's CS: in an .EXE, where CS is the
   code segment, a real DOS crashes or returns to garbage. This stops with an explanation
   instead (false). `what` names the call in the message. */
[[nodiscard]] bool dos_kernel_check_psp_exit(DosMachine *machine, const char *what);

/* For the history: what an INT 21h about to run does to the disk that cannot be undone
   ("criar arquivo"...), or nullptr. */
const char *dos_kernel_irreversible_effect(const DosMachine *machine);

/* The file position of each open handle, for saving and restoring them with the history. */
bool dos_kernel_file_position(const DosMachine *machine, int handle, uint64_t *position);
void dos_kernel_set_file_position(DosMachine *machine, int handle, uint64_t position);

void dos_kernel_close_files(DosMachine *machine);
