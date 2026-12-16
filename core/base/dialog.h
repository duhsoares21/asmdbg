/*
 * base/dialog.h — the message boxes of Windows, for programs that have no window of their own
 * (the uninstaller asks once and tells how it went).
 */
#pragma once

#include "base/str.h"

/* Asks a yes/no question; true for yes. */
bool dialog_ask(Str title, Str text);

/* Shows a message with an OK button, with the error icon when `is_problem`. */
void dialog_tell(Str title, Str text, bool is_problem);
