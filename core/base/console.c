/*
 * base/console.c — attaching to a console and waiting for a key. See console.h.
 */
#include "base/console.h"

#include <windows.h>

#include "base/arena.h"
#include "base/win32.h"

void console_ignore_interrupts(void) {
    SetConsoleCtrlHandler(nullptr, TRUE);
}

bool console_attach(uint32_t process_id, uint32_t *error_code) {
    FreeConsole();
    /* A process that has just started may not have its console yet (ERROR_INVALID_HANDLE):
       it gets a moment before the attach counts as failed. */
    for (int attempt = 0;; attempt++) {
        if (AttachConsole(process_id)) {
            return true;
        }
        *error_code = GetLastError();
        if (*error_code != ERROR_INVALID_HANDLE || attempt == 50) {
            return false;
        }
        Sleep(20);
    }
}

/* A key press that types something or is a key of its own; Shift, Ctrl and Alt alone are
   not (msvcrt.getwch, which the Python version used, does not return for them either). */
static bool is_key_press(const INPUT_RECORD *record) {
    if (record->EventType != KEY_EVENT || !record->Event.KeyEvent.bKeyDown) {
        return false;
    }
    WORD key = record->Event.KeyEvent.wVirtualKeyCode;
    return key != VK_SHIFT && key != VK_CONTROL && key != VK_MENU && key != VK_CAPITAL;
}

void console_prompt(Str text) {
    HANDLE output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                nullptr);
    HANDLE input = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                               nullptr);
    if (output != INVALID_HANDLE_VALUE) {
        Arena scratch;
        arena_init(&scratch, 4096);
        wchar_t *wide = win32_wide_from_str(&scratch, text);
        DWORD written;
        WriteConsoleW(output, wide, (DWORD)wcslen(wide), &written, nullptr);
        arena_free(&scratch);
    }
    if (input != INVALID_HANDLE_VALUE) {
        FlushConsoleInputBuffer(input);
        for (;;) {
            INPUT_RECORD record;
            DWORD count = 0;
            if (!ReadConsoleInputW(input, &record, 1, &count) || count == 0
                || is_key_press(&record)) {
                break;
            }
        }
    }
    HANDLE handles[] = { output, input };
    for (size_t i = 0; i < 2; i++) {
        if (handles[i] != INVALID_HANDLE_VALUE) {
            CloseHandle(handles[i]);
        }
    }
}
