/*
 * nasm/listing.h — a unit assembled again with a listing, to learn where each instruction
 * line lands.
 *
 * The text of `nasm -E` (each line already tied to its original source, nasm/preprocess) is
 * written out and assembled with -l. Line k of the listing is line k of that text, with its
 * offset in its section and the bytes it emits; through the parser, line k is one statement,
 * and through it a line of the original source. The instruction lines that emit bytes become
 * the lines of a source map (nasm/srcmap).
 *
 * Both debuggers use this: the DOS one (dos/program, -f bin and -f obj) and the gdb one
 * (gdb/srcmap, win64 and elf64).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"
#include "nasm/preprocess.h"
#include "nasm/srcmap.h"
#include "nasm/symbols.h"
#include "nasm/unit.h"

/* A line of the assembled text that emits code or data. */
typedef struct {
    int line;                   /* line of the assembled text, from 1 */
    uint64_t offset;            /* in its section */
    uint64_t size;              /* 0 when the bytes are unknown, as for a `resb` */
    /* The bytes, -1 inside the marks of a relocated value ([..], (..)); nullptr when the
       rows of the line did not show `size` bytes. */
    const int16_t *code;
} NasmListingLine;

/* The lines of a `nasm -l` listing that emit something, in the order they first appear. A
   line that emits more than one listing row (long data, `times`) counts the bytes of the
   rows that follow on. */
Vec nasm_listing_parse(Arena *arena, Str text);             /* of NasmListingLine */

/* The preprocessed text, one line each as nasm -E wrote it, then `tail`. */
Str nasm_listing_source_text(Arena *arena, const NasmPreprocessed *preprocessed, Str tail);

/* Runs `nasm -f FORMAT -l LISTING -o OUTPUT SOURCE` in the unit's folder, with the unit's
   nasm. Fails when nasm cannot start or reports an error (its message is in `error`). */
[[nodiscard]] bool nasm_listing_assemble(Arena *arena, const NasmUnit *unit, Str format,
                                         Str source, Str listing, Str output, Error *error);

/*
 * A unit's listing by line number, and the statement of each line. The parser skips blank
 * lines, so statement k is the k-th line of the text that is not blank.
 */
typedef struct {
    const NasmSymbolTable *table;
    Vec listing;                        /* NasmListingLine, sorted by line */
    const NasmListingLine **by_line;    /* [line] -> listing entry or nullptr; from 1 */
    int *statement_of_line;             /* [line] -> statement index or -1 */
    int *line_of_statement;             /* [statement] -> line */
    size_t line_count;
} NasmUnitListing;

/* Indexes `listing` (parsed from the listing of `table`'s text; it gets sorted). */
void nasm_listing_index(Arena *arena, const NasmSymbolTable *table, Vec listing,
                        NasmUnitListing *indexed);

/* Adds to `map`, as unit `unit`, the listed statements that are instructions and emit
   bytes. */
void nasm_listing_add_code_lines(NasmSourceMap *map, int unit, const NasmUnitListing *listing);
