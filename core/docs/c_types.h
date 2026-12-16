/*
 * docs/c_types.h — the C types of a documentation source, read well enough to pass them to a
 * function from assembly.
 *
 * Function pages show a call example in NASM, generated from the function's prototype
 * (docs/call_example.h). To pass each argument in the right register, the generator needs the
 * size, alignment and class of every type: a scalar, a pointer, a struct laid out field by
 * field. Those come from the documentation itself: the "Syntax" blocks of the type pages hold
 * the typedefs, structs, unions and enums, and are fed to a DocsTypes before any prototype is
 * resolved. This is not a C parser; it reads the declaration shapes the documentation uses,
 * exactly as the TypeDB of asmdbg/docs/callgen.py did, so both generate the same examples.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    DOCS_TYPE_UNKNOWN,          /* not declared, or opaque: only usable through a pointer */
    DOCS_TYPE_VOID,
    DOCS_TYPE_INTEGER,
    DOCS_TYPE_FLOAT,            /* float or double */
    DOCS_TYPE_POINTER,
    DOCS_TYPE_STRUCT,           /* a struct or a union */
} DocsTypeKind;

typedef struct DocsType DocsType;

typedef struct {
    size_t offset;
    const DocsType *type;
} DocsField;

struct DocsType {
    DocsTypeKind kind;
    size_t size;
    size_t alignment;
    bool is_signed;
    bool is_union;
    Vec fields;                 /* struct: DocsField; an array field has one per element */
};

/* A type with a fixed meaning, known before any declaration is read: int, Uint32, size_t...
   An importer adds its own (handles of other APIs) with docs_types_init. */
typedef struct {
    const char *name;
    uint8_t size;
    DocsTypeKind kind;          /* UNKNOWN for a type only used through pointers (FILE) */
    bool is_signed;
} DocsScalar;

typedef struct {
    Arena *arena;
    Map scalars;                /* name -> const DocsScalar * */
    Map aliases;                /* typedef name -> Str * the type it stands for */
    Map records;                /* struct or union tag -> its body (private to c_types.c) */
    Map resolved;               /* type as written -> const DocsType *, once resolved */
} DocsTypes;

/* An empty set of declarations in `arena`, knowing the standard scalars and `extra` ones
   (which win over a standard one with the same name). */
void docs_types_init(DocsTypes *types, Arena *arena, const DocsScalar *extra, size_t extra_count);

/* Reads the typedefs, structs and unions of a block of C code. Order matters, as in the
   Python version: a later typedef of a struct replaces an earlier one, a later plain typedef
   does not. */
void docs_types_add_code(DocsTypes *types, Str code);

/* The type `text` stands for: "const SDL_Rect *" is a pointer, "SDL_FRect" a struct of four
   floats. Results are remembered by text, as Python's cache did. */
const DocsType *docs_types_resolve(DocsTypes *types, Str text);
