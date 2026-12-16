/*
 * analysis/c_declarations.h — the names a C file declares and where each one is seen (phase
 * C10c: go to definition and usages in C).
 *
 * A light reader over the tokens of analysis/c_lexer, not a compiler: it follows braces,
 * parentheses and declarations well enough to tell a function definition from a prototype, a
 * global from a local or a parameter, a struct member from a variable, and to know the tokens
 * where each local name is visible (from its declaration to the end of its block; a parameter
 * in its whole function; a `for` variable in its loop). It knows no types: inside a block, a
 * statement is a declaration when it starts with a keyword of a type, or looks like
 * `Name name`, `Name *name` followed by `;`, `=`, `,`, `[` or `)`. At file level every
 * statement is a declaration, and names in front of the declarator (`DECLSPEC int SDLCALL
 * f(...)`) are taken as decorations: the declared name is the last one before the
 * parameters.
 *
 * Macros are not expanded and `#if` is not evaluated; `#define NAME` declares NAME from its
 * line on. Positions of visibility are counted in code tokens (tokens outside preprocessor
 * lines): c_file_position gives the position of any token.
 *
 * Everything lives in the arena given to c_declarations_read.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "analysis/c_lexer.h"
#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    CDECL_FUNCTION,             /* with its body */
    CDECL_PROTOTYPE,
    CDECL_VARIABLE,             /* a definition, at file level or in a block */
    CDECL_EXTERN,               /* an extern variable declaration */
    CDECL_PARAMETER,
    CDECL_MEMBER,               /* of a struct or union */
    CDECL_ENUMERATOR,
    CDECL_TYPE,                 /* a typedef name, a struct/union/enum tag */
    CDECL_DEFINE,
} CDeclKind;

typedef struct {
    Str name;
    CDeclKind kind;
    bool is_file_level;         /* outside functions: the other files may see it */
    bool is_static;
    size_t token;               /* the name's token in CFile.tokens */
    size_t visible_from;        /* code positions [visible_from, visible_to) */
    size_t visible_to;
    Str owner;                  /* members: the tag of their struct/union; empty: none */
} CDeclaration;

typedef struct {
    Str path;
    Str text;
    bool is_header;
    Vec tokens;                 /* CToken: every token of the file */
    Vec positions;              /* size_t per token: the code tokens before it */
    size_t code_count;
    Vec declarations;           /* CDeclaration, in the order they were read */
} CFile;

/* Reads the declarations of `text`, the contents of `path`. */
void c_declarations_read(CFile *file, Arena *arena, Str path, Str text);

/* The code position of a token of file->tokens. */
size_t c_file_position(const CFile *file, size_t token);

/* Whether `name` is a C keyword (int, return, sizeof...): never a declared name. */
bool c_is_keyword(Str name);

/* "function", "prototype", "variable", "extern", "parameter", "member", "enumerator", "type",
   "define". */
const char *c_decl_kind_name(CDeclKind kind);
