/*
 * server/navigate.h — go to definition and find usages in the project's code (phase E4).
 *
 * The definitions come from what the front end already knows: the symbol tables of the units
 * (labels, local labels with their full name Function.x, equ, data, strucs and their fields,
 * each at its file and line after %include), the preprocessor directives (%define, %assign,
 * %macro) and, for C, a reading of the project's .c and .h text (function definitions,
 * #define, struct/union/enum/typedef). Usages are a text search on word boundaries, outside
 * comments; a local label is only searched inside its function.
 *
 * From a C file, server/c_navigate answers instead (phase C10c): C scopes, locals, members,
 * definitions before prototypes; the text reader stays as the fallback and for asm files.
 *
 * Columns are counted in characters, not bytes, as the UI's editor counts them.
 *
 * The index is built once and kept by the server until a file changes; it lives in the arena
 * given to navigate_build. Answers are Value trees in the caller's arena, shaped as the
 * protocol sends them.
 */
#pragma once

#include "analysis/project.h"
#include "base/arena.h"
#include "base/file.h"
#include "base/map.h"
#include "base/str.h"
#include "base/value.h"
#include "base/vec.h"
#include "nasm/symbols.h"
#include "server/c_navigate.h"

typedef struct {
    Str name;
    Str kind;                   /* label local equ data struc field macro define function type
                                   extern common */
    Str file;                   /* absolute */
    int line;
    int column;                 /* in characters */
    Str scope;                  /* global, local, extern, or empty */
} NavDefinition;

typedef struct {
    int line;
    Str name;
} NavLabel;

typedef struct {
    Arena *arena;
    Map definitions;            /* name -> Vec of NavDefinition, in order of first definition */
    Map labels;                 /* path key -> Vec of NavLabel (non-local labels), by line */
    Map externs;                /* name -> Vec of NavDefinition */
    Vec files;                  /* Str: the project's files, where usages are searched */
    Vec stamps;                 /* FileStamp, one per file, to know when to rebuild */
    Map ignore_case_names;      /* lower-case name -> name, for %idefine and %imacro */
    CNavigation c_navigation;   /* the C files, read for definitions and usages in C */
} NavIndex;

/* Builds the index from the units' tables and the project's C sources and headers. */
void navigate_build(NavIndex *index, Arena *arena, const Project *project,
                    const NasmSymbolTable *tables, size_t table_count);

/* Whether a file of the index changed or disappeared since it was built. */
bool navigate_is_stale(const NavIndex *index);

/* The definitions of `word` at `file`:`line`: {word, defs, external[, externs]}. `column` (in
   characters, -1 when unknown) tells which `word` of a C line is meant. */
Value *navigate_definition(const NavIndex *index, Arena *arena, Str file, int line, int column,
                           Str word);

/* Its usages, the definition included and marked: {word, hits, truncated}. */
Value *navigate_references(const NavIndex *index, Arena *arena, Str file, int line, int column,
                           Str word);

/* The non-local label whose code holds `line` of `file`; empty when none. */
Str navigate_enclosing_label(const NavIndex *index, Str file, int line);

/* The lines of a file, read into `arena` (Python's splitlines); empty when it cannot be
   read. */
Vec navigate_lines(Arena *arena, Str path);                             /* Str */

/* The first definition of `name` (an entry of `definitions`), or nullptr. */
const NavDefinition *navigate_first(const NavIndex *index, Str name);

/* Whether `path` names a C file (.c, .h). */
bool navigate_is_c_file(Str path);
