/*
 * docs/call_example.h — the call examples of function pages: a call in C and the minimal
 * call in NASM, generated from the prototype.
 *
 * An example only shows how to call the function: each parameter becomes a variable named
 * after it (in NASM, a .bss label the size of its type), the result goes to "result" ("result_"
 * when a parameter already has that name), and there is no comment and no logic beyond the
 * call. Two ABIs:
 *
 *   System V AMD64 (Linux, the SDL pages): integers and pointers in rdi, rsi, rdx, rcx, r8,
 *   r9; float and double in xmm0-7; a struct up to 16 bytes split in eightbytes of class
 *   INTEGER or SSE, larger ones on the stack; the return in rax/rdx or xmm0/xmm1, a large
 *   struct through a hidden pointer in rdi; al = vector registers used, for variadic calls;
 *   the call goes through the PLT ("wrt ..plt").
 *
 *   Microsoft x64 (the Win32 pages): rcx, rdx, r8, r9 or xmm0-3 by position, the rest on the
 *   stack above 32 bytes of shadow space, rsp aligned to 16 at the call; a struct of 1, 2, 4
 *   or 8 bytes by value, any other size through a pointer to a copy; the call goes through
 *   the import table ("call [rel __imp_X]").
 *
 * This is asmdbg/docs/callgen.py; the text of both versions is the same, byte for byte.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"
#include "docs/c_prototype.h"
#include "docs/c_types.h"

/* The NASM call, System V or Microsoft x64, in `arena`. False when it cannot be generated,
   with the reason in `reason` (Portuguese, as the Python version wrote it: an inline function
   has no symbol to call, a parameter's type is unknown). */
[[nodiscard]] bool docs_call_example_sysv(Arena *arena, const DocsPrototype *prototype,
                                          DocsTypes *types, Str *text, Str *reason);
[[nodiscard]] bool docs_call_example_win64(Arena *arena, const DocsPrototype *prototype,
                                           DocsTypes *types, Str *text, Str *reason);

/* The call in C: "SDL_Window *result = SDL_CreateWindow(title, w, h, flags);". */
Str docs_call_example_c(Arena *arena, const DocsPrototype *prototype);

/* The notes under a System V example (a Vec of notes, each a Vec of DocsSpan, in English like
   the rest of the documentation): what may be left out in some builds ("wrt ..plt" and
   "default rel" without PIE) and what looks optional but is not (movzx/movsx, al). */
Vec docs_call_example_sysv_notes(Arena *arena, Str text);
