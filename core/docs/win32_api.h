/*
 * docs/win32_api.h — the declarations of the Win32 functions, structures and messages the
 * documentation covers, and what is generated from them.
 *
 * The sdk-api pages have no Syntax block (Learn builds it from the headers), so the
 * declarations are written here, with the parameter names of the pages, as in
 * asmdbg/docs/win32docs.py (PROTOS, STRUCTS, CALLBACKS, CONSTANTS; a test there checks them
 * against the mingw-w64 headers). From them come the page's Syntax and its examples: a
 * function gets the C call and the Microsoft x64 NASM call (docs/call_example.h), a structure
 * its C definition and a NASM `struc` with the alignment padding written out, a message its
 * `#define` and an `equ`. Each NASM variant carries notes, in English like the rest of the
 * documentation, on what may be written differently and what looks optional but is not.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"
#include "docs/c_prototype.h"
#include "docs/c_types.h"

/* The Windows types and every structure, ready to resolve the prototypes. */
void docs_win32_types(DocsTypes *types, Arena *arena);

/* Whether `name` is a function listed here; then its prototype and its declaration as the
   page shows it ("BOOL ShowWindow(HWND hWnd, int nCmdShow);"). */
bool docs_win32_function(Arena *arena, Str name, DocsPrototype *prototype, Str *syntax);

/* Whether `name` is a structure listed here; then its C definition ("typedef struct tagPOINT
   {...} POINT;"), its NASM `struc` and the notes under it. */
bool docs_win32_struct(Arena *arena, Str name, DocsTypes *types, Str *c_text, Str *nasm,
                       Vec *notes);

/* The typedef of a callback type listed here (WNDPROC); empty when `name` is not one. */
Str docs_win32_callback(Str name);

/* Whether `name` is a message or notification code listed here, and its value. */
bool docs_win32_constant(Str name, uint32_t *value);

/* The notes (a Vec of DocsSpan each) under a Microsoft x64 call example. */
Vec docs_win32_call_notes(Arena *arena, Str nasm);

/* The note under an `equ` example. */
Vec docs_win32_constant_notes(Arena *arena);
