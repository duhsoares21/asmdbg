/*
 * server/c_navigate.h — go to definition and usages inside the project's C (phase C10c).
 *
 * The C files of the project are read once by analysis/c_declarations; a name under the
 * cursor is then resolved as C resolves it: a member after '.' or '->', else the innermost
 * local or parameter visible there, else the file-level names of this file and of the other
 * files (a static name only in its own file). Definitions come first: a function's body, then
 * its prototypes; a variable's definition, then its extern declarations.
 *
 * Usages are the tokens that resolve to the same thing: a local only inside its scope, a
 * global in every C file where no local of the same name hides it. Members are matched by
 * name only (the reader knows no types), so `a.x` and `b.x` are usages of every member x.
 * Comments and strings are never usages.
 *
 * server/navigate uses this for C files and adds what only it knows: the asm labels of a
 * function the C declares but the asm defines, and the asm lines that use a C global.
 */
#pragma once

#include "analysis/c_declarations.h"
#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    CFile file;
    Vec line_starts;            /* size_t: the byte where each line starts */
} CNavFile;

typedef struct {
    Vec files;                  /* CNavFile */
} CNavigation;

typedef struct {
    const CNavFile *file;
    const CDeclaration *declaration;
} CNavDeclaration;

typedef enum : uint8_t {
    CNAV_LOCAL,                 /* a local or a parameter */
    CNAV_MEMBER,
    CNAV_FILE_LEVEL,
} CNavScope;

typedef struct {
    Str name;
    CNavScope scope;
    Vec declarations;           /* CNavDeclaration, definitions first */
    bool is_shared;             /* a non-static function or variable: the asm may use it */
    bool has_body;              /* a function body or a variable definition is in the C */
} CNavResult;

typedef struct {
    Str file;                   /* absolute */
    int line;
    int column;                 /* in characters */
    int length;                 /* in characters */
    Str text;                   /* the line, stripped */
    bool is_definition;         /* the name of one of the result's declarations */
} CNavUsage;

/* Reads the C files among `paths` (Str, absolute); files that cannot be read are left out. */
void c_navigation_build(CNavigation *navigation, Arena *arena, const Vec *paths);

/* The name `word` at `line` of `file` (`column` in characters, -1 when unknown: the first
   `word` of the line). False when the file is not one of the C files read, the word is not a
   name on that line, or nothing declares it. */
bool c_navigation_resolve(const CNavigation *navigation, Arena *arena, Str file, int line,
                          int column, Str word, CNavResult *result);

/* A non-static function or variable of the C called `name`, as the asm sees it (it names C
   globals by `extern`). False when the C has none. */
bool c_navigation_shared(const CNavigation *navigation, Arena *arena, Str name,
                         CNavResult *result);

/* The usages of a resolved name (CNavUsage), at most `limit`; `truncated` says if more were
   left out. */
Vec c_navigation_usages(const CNavigation *navigation, Arena *arena, const CNavResult *result,
                        size_t limit, bool *truncated);

/* The scope a declaration is shown with: "global", "file", "local" or "member". */
const char *c_navigation_scope_name(const CDeclaration *declaration);

/* The line and the column (in characters) of a declaration's name. */
void c_navigation_place(const CNavFile *file, const CDeclaration *declaration, int *line,
                        int *column);
