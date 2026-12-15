/*
 * nasm/directives.h — the scan of the original source, before `nasm -E`.
 *
 * NASM's preprocessor removes everything that is not code: %define, %if, %macro, %include
 * disappear from the `nasm -E` output. Several things only exist there, so this scan reads
 * the sources themselves and keeps:
 *   - every directive, where it is, and whether it sits in an active %if branch (the
 *     hygiene rules look at %define, the analysis needs to know which code was assembled);
 *   - the bodies of multi-line macros: NASM 3 marks a macro's expansion with the line of
 *     its definition, and the preprocessor step (nasm/preprocess) moves it back to the call;
 *   - which lines call a macro, and which files were included.
 *
 * Conditions are evaluated here when that is easy: %ifdef/%ifndef, %ifidn/%ifidni,
 * %ifmacro and %if with an integer expression (and their %elif forms). The rest stay
 * unknown, and nasm/preprocess settles them from what `nasm -E` emitted.
 *
 * Everything lives in the arena given to nasm_scan_directives.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"
#include "nasm/unit.h"

/* A place in a source file. */
typedef struct {
    Str file;                   /* absolute path */
    int line;                   /* from 1 */
} NasmPosition;

/* An answer that may not be known: whether a %if branch was assembled, for instance. */
typedef enum : uint8_t {
    NASM_NO,
    NASM_YES,
    NASM_UNKNOWN,
} NasmMaybe;

typedef struct {
    Str name;                   /* lower case, without the '%' */
    Str args;
    NasmPosition position;
    NasmMaybe is_active;
    int branch;                 /* index in NasmDirectiveScan.branches; -1: file level */
    Str target;                 /* %include: the file found; empty when not found */
} NasmDirective;

/* One branch of an %if/%elif/%else, up to the next directive of the same block. */
typedef struct {
    Str file;
    int start;                  /* line of the directive that opens the branch */
    int end;                    /* line of the directive that closes it */
    int parent;                 /* the enclosing branch; -1: file level */
    NasmMaybe is_active;
    Vec content;                /* int: lines of code directly inside the branch */
} NasmBranch;

typedef struct {
    Str name;
    Str params;
    NasmPosition position;      /* the %macro line */
    int end;                    /* the %endmacro line; the body is in between */
    NasmMaybe is_active;
} NasmMacro;

typedef struct {
    NasmPosition position;
    Str args;
} NasmMissingInclude;

typedef struct {
    Vec directives;             /* NasmDirective, in source order (includes expanded in place) */
    Vec branches;               /* NasmBranch */
    Vec macros;                 /* NasmMacro: multi-line macros defined in the sources */
    Vec files;                  /* Str: the source, then each included file once */
    Vec missing_includes;       /* NasmMissingInclude */
    /* NasmPosition: lines that call a multi-line macro of the sources. A file included
       twice lists its calls twice. */
    Vec invocations;
    /* "line:file" -> the NasmMacro whose body holds that line (see nasm_macro_at). */
    Map macro_lines;
} NasmDirectiveScan;

/* Scans the unit's source and, recursively, the files it includes. Fails only when a file
   that exists cannot be read. */
[[nodiscard]] bool nasm_scan_directives(Arena *arena, const NasmUnit *unit,
                                        NasmDirectiveScan *scan, Error *error);

/* The macro whose body contains `position`, or nullptr. */
const NasmMacro *nasm_macro_at(const NasmDirectiveScan *scan, NasmPosition position);

/* Whether two paths name the same file as Windows sees it: case and slash do not matter. */
bool nasm_same_file(Str a, Str b);
