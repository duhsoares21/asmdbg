/*
 * docs/c_prototype.h — a function's prototype, as written on its documentation page.
 *
 * The call examples (docs/call_example.h) are generated from the prototype of the "Syntax"
 * block: the return type, the name, and each parameter's type and name. Comments,
 * preprocessor lines, a body after the declaration and the annotation macros of the headers
 * are ignored. This is parse_proto of asmdbg/docs/callgen.py.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    Str type;                   /* as written, without the name: "const char *" */
    Str name;                   /* the parameter's name, or "argN" when it has none */
} DocsParameter;

typedef struct {
    Str return_type;            /* without storage words: "SDL_Window *" */
    Str name;
    Vec parameters;             /* DocsParameter */
    bool is_variadic;
    bool is_inline;             /* static inline in a header: no symbol to call from asm */
} DocsPrototype;

/* Reads "SDL_Window * SDL_CreateWindow(const char *title, int w, ...);" into `prototype`, in
   `arena`. Comments, preprocessor lines, a body after the declaration and the attribute
   macros (SDL_ACQUIRE(x), __attribute__((...))...) are ignored. False when `code` has no
   function declaration. */
[[nodiscard]] bool docs_prototype_parse(Arena *arena, Str code, DocsPrototype *prototype);
