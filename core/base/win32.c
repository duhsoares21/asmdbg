/*
 * base/win32.c — UTF-8/UTF-16 conversion and system error messages.
 */
#include "base/win32.h"

#include <stdarg.h>
#include <stdio.h>

#include <windows.h>

wchar_t *win32_wide_from_str(Arena *arena, Str text) {
    if (text.length == 0) {
        return arena_alloc(arena, sizeof(wchar_t));
    }
    int wide_length = MultiByteToWideChar(CP_UTF8, 0, text.data, (int)text.length, nullptr, 0);
    wchar_t *wide = arena_alloc(arena, ((size_t)wide_length + 1) * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, text.data, (int)text.length, wide, wide_length);
    return wide;
}

Str win32_str_from_wide(Arena *arena, const wchar_t *wide) {
    /* With -1 as the length, the count includes the '\0'; the Str leaves it out. */
    int length = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    char *text = arena_alloc(arena, (size_t)length);
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, length, nullptr, nullptr);
    return (Str){ text, (size_t)length - 1 };
}

void win32_error_from_last(Error *error, const char *format, ...) {
    DWORD code = GetLastError();

    char context[ERROR_MESSAGE_CAPACITY];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(context, sizeof context, format, arguments);
    va_end(arguments);

    wchar_t wide_message[ERROR_MESSAGE_CAPACITY];
    DWORD wide_length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                       nullptr, code, 0, wide_message,
                                       ERROR_MESSAGE_CAPACITY, nullptr);
    if (wide_length == 0) {
        error_set(error, "%s: Windows error %lu", context, (unsigned long)code);
        return;
    }

    char message[ERROR_MESSAGE_CAPACITY];
    int length = WideCharToMultiByte(CP_UTF8, 0, wide_message, (int)wide_length,
                                     message, sizeof message - 1, nullptr, nullptr);
    message[length] = '\0';
    Str trimmed = str_trim((Str){ message, (size_t)length });  /* system messages end in CRLF */
    error_set(error, "%s: %.*s (error %lu)", context, STR_PRINT(trimmed), (unsigned long)code);
}
