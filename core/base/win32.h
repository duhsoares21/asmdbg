/*
 * base/win32.h — what every Windows-facing module of base needs.
 *
 * The core keeps text in UTF-8, while the Windows API takes UTF-16 (the "W" functions). The
 * conversions live here, together with turning GetLastError into a readable message, so
 * that file.c and process.c stay about files and processes. Only modules inside base use
 * this header; the rest of the core never sees Windows types.
 */
#pragma once

#include <wchar.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

/* A '\0'-terminated UTF-16 copy of `text` in `arena`. */
wchar_t *win32_wide_from_str(Arena *arena, Str text);

/* A UTF-8 copy of the '\0'-terminated UTF-16 string `wide` in `arena`. */
Str win32_str_from_wide(Arena *arena, const wchar_t *wide);

/* Sets `error` to "<context>: <system message for GetLastError()>", with the context
   formatted printf style. Call it right after the failing API call, before anything else
   can change the last error. */
[[gnu::format(gnu_printf, 2, 3)]]
void win32_error_from_last(Error *error, const char *format, ...);
