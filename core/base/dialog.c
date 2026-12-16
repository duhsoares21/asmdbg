/*
 * base/dialog.c — MessageBoxW. See dialog.h.
 */
#include "base/dialog.h"

#include <windows.h>

#include "base/win32.h"

static int show(Str title, Str text, UINT flags) {
    Arena scratch;
    arena_init(&scratch, 4096);
    int answer = MessageBoxW(nullptr, win32_wide_from_str(&scratch, text),
                             win32_wide_from_str(&scratch, title), flags | MB_SETFOREGROUND);
    arena_free(&scratch);
    return answer;
}

bool dialog_ask(Str title, Str text) {
    return show(title, text, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

void dialog_tell(Str title, Str text, bool is_problem) {
    show(title, text, MB_OK | (is_problem ? MB_ICONERROR : MB_ICONINFORMATION));
}
