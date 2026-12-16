/*
 * server/complete.h — completion and the signature tip in the editor (phase E5).
 *
 * Candidates depend on where the cursor is, in asm: at the start of a line, instructions,
 * directives and the project's macros; after call/jmp/jcc, labels (the current function's
 * local labels too), functions, externs and the functions of the libraries the project uses
 * (from the offline documentation); inside [], registers, data, equ, struc fields; after
 * "Struc.", that struc's fields; other operands, registers and symbols. In C: keywords, the
 * project's definitions and the libraries' functions, macros and types.
 *
 * The signature comes from the C definition in the project or from the documentation, with
 * the register (or stack slot) of each argument in the convention of the call: SysV for
 * *_sysv and the [[abi_rule]]s that say so, otherwise the project's default.
 *
 * Answers are Value trees in the caller's arena, shaped as the protocol sends them.
 */
#pragma once

#include "analysis/project.h"
#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/value.h"
#include "base/vec.h"
#include "server/navigate.h"

typedef struct {
    Str name;
    Str kind;                   /* function, macro, datatype, struct, enum, enumerator... */
    Str signature;              /* on one line; may be empty */
} LibraryEntry;

typedef struct {
    Str signature;              /* white space collapsed */
    Str library;
} LibrarySignature;

/* What the offline documentation knows about the libraries' names. */
typedef struct {
    Map by_library;             /* library -> Vec of LibraryEntry */
    Map signatures;             /* function name -> LibrarySignature */
} LibraryCatalog;

/* Reads the documentation's pages: `rows` is an array of [library, title, kind, signature]
   (nullptr: no documentation installed). Everything lives in `arena`. */
void complete_catalog_init(LibraryCatalog *catalog, Arena *arena, const Value *rows);

/* The libraries a project's text uses: always "c", then sdl3, sdl3_ttf, sdl3_mixer,
   sdl3_image and win32 when their names appear. */
Vec complete_libraries_for(const LibraryCatalog *catalog, Arena *arena, Str text);   /* Str */

/* The candidates for the cursor at `column` of `text` (line `line` of `file`):
   {prefix, context, items, total}. */
Value *complete_items(const NavIndex *index, const LibraryCatalog *catalog,
                      const Vec *libraries, Arena *arena, Str file, int line, Str text,
                      int column);

/* The signature of `name` as seen from `file`, or an empty object when it is unknown. */
Value *complete_signature(const NavIndex *index, const LibraryCatalog *catalog,
                          const Project *project, Arena *arena, Str name, Str file);
