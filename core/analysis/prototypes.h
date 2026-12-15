/*
 * analysis/prototypes.h — C prototypes: the functions the asm calls, their parameters and
 * results, read from the project's C sources and the library headers.
 *
 * The analysis checks each call against the callee's prototype: is a pointer passed where
 * the parameter is a pointer, a float in an xmm register, the result tested with its full
 * width? This is not a C compiler. It reads the declarations of ordinary wrappers and
 * headers, which is all the checks need:
 *   - comments, preprocessor lines and function bodies are removed;
 *   - object-like macros (#define NAME value) are expanded; #if is not evaluated, so the
 *     first definition of a name wins;
 *   - __attribute__((...)), __declspec(...) and decoration words (extern, static, inline,
 *     SDLCALL...) are dropped;
 *   - a type it cannot work out and that is not a pointer becomes "unknown", and the rules
 *     do not check parameters of unknown type.
 *
 * It behaves exactly as the Python reader, which was written with regular expressions,
 * including its quirks: the tests compare the two on the corpus, the examples and the SDL
 * headers. Where a quirk shows, a comment in the .c says so.
 *
 * Everything lives in the arena given to prototypes_init.
 */
#pragma once

#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    CTYPE_INT,
    CTYPE_FLOAT,
    CTYPE_BOOL,
    CTYPE_POINTER,
    CTYPE_VOID,
    CTYPE_UNKNOWN,
} CTypeKind;

typedef struct {
    CTypeKind kind;
    int bits;                   /* int, float, bool; 64 for pointers; 0 for void and unknown */
    Str base;                   /* the type name without '*': for a pointer, what it points to */
    int level;                  /* levels of pointer: 1 for T*, 2 for T** */
} CType;

typedef struct {
    Str name;                   /* p0, p1... when the declaration names none */
    CType type;
} CParameter;

typedef struct {
    Str name;
    CType result;
    Vec parameters;             /* CParameter */
    bool is_variadic;
    bool is_defined;            /* has a body: defined in the project's C */
    Str file;
    int line;
    bool has_sysv_attribute;    /* __attribute__((sysv_abi)) */
} CFunction;

typedef struct {
    Arena *arena;
    bool is_llp64;              /* Windows: long is 32 bits */
    Map functions;              /* name -> CFunction */
    Map typedefs;               /* name -> Str: the type the name stands for */
    Map defines;                /* name -> Str: the value of an object-like macro */
    Map variables;              /* name -> Str: the file that declares or defines it */
} Prototypes;

void prototypes_init(Prototypes *prototypes, Arena *arena, bool is_llp64);

/* Reads the declarations of one C file (or header) into `prototypes`. A function keeps its
   first declaration, unless a later one has a body and the first did not. */
void prototypes_read(Prototypes *prototypes, Str text, Str file);

/* Reads every C source whole; then, for the names of `wanted` (Str) still unknown, searches
   the headers under `include_dirs` and takes only the declarations of those names (and the
   typedefs and macros on the way). A file that cannot be read is skipped. */
void prototypes_load(Prototypes *prototypes, const Vec *sources, const Vec *include_dirs,
                     const Vec *wanted);

/* The function called `name`, or nullptr. */
const CFunction *prototypes_function(const Prototypes *prototypes, Str name);

/* What a type written in C means, with the typedefs read so far: "const char *" is a
   pointer to char, "Uint32" an int of 32 bits. */
CType prototypes_type(const Prototypes *prototypes, Str text);

/* The type T* of a value of type T, and the type T of what a T* points to (for T*, an
   unknown T; for T**, the pointer T*). */
CType ctype_address(CType type);
CType ctype_target(CType type);

/* "char*", "SDL_Window**", "int": the base (or the kind when there is none) and a '*' per
   level. */
Str ctype_text(Arena *arena, CType type);

/* "int", "float", "bool", "ptr", "void", "unknown". */
Str ctype_kind_name(CTypeKind kind);
