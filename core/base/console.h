/*
 * base/console.h — the text console of Windows, for asmdbg-console-host.
 *
 * A console program run by the debugger gets a console window of its own, and Windows closes
 * that window as soon as the last process attached to it exits: a short program only flashes.
 * The console host stays attached to the program's console, so the window outlives the
 * program, shows the exit code and waits for a key, as Visual Studio's "Press any key" does.
 */
#pragma once

#include <stdint.h>

#include "base/str.h"

/* Ctrl+C and Ctrl+Break reach every process of a console: the program decides what to do,
   the host ignores them. */
void console_ignore_interrupts(void);

/* Leaves the current console (if any) and attaches to the console of process `process_id`.
   False when it cannot; the system's error code goes to `error_code`. */
bool console_attach(uint32_t process_id, uint32_t *error_code);

/* Writes `text` to the console, drops the keys typed so far (keys pressed while the program
   ran must not close the window) and waits for one key. Does nothing without a console. */
void console_prompt(Str text);
