/*
 * dos/srcmap.h — the map between addresses of a DOS program and lines of its .asm sources.
 *
 * NASM writes no line information for DOS programs. The debugger assembles the text of
 * `nasm -E` again (each line already tied to its original source) with a listing (-l): line k
 * of the listing is line k of the preprocessed text, with its offset in its section. What is
 * left is where each section lands:
 * - a .COM (nasm -f bin) gets `[map all]` at the end of the text; the map gives each section's
 *   start and each label's address, all relative to the PSP segment;
 * - an .EXE is linked by the same linker as the build (dos/omf): each object's segment lands
 *   where the link put it, in the image loaded at PSP + 10h.
 *
 * Addresses here are linear (segment * 16 + offset), the same as the machine's breakpoints.
 *
 * This module reads the listing and the map, and keeps the lines, the section bases and the
 * symbols, answering "which line is at this address" and "which addresses does this line
 * have". Deciding which listing lines are instructions, and where labels without an offset
 * are, needs the NASM parser and symbol table: dos/program does that and adds the lines and
 * labels with dos_srcmap_add_line and dos_srcmap_set_symbol_default.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"
#include "dos/omf.h"

/* ------------------------------------------------------------------ NASM output */

/* A source line that emits code or data: its offset in its section and its byte count
   (0 when the bytes are unknown, as for a `resb`). */
typedef struct {
    int line;                   /* line of the assembled text, from 1 */
    uint64_t offset;
    uint64_t size;
} DosListingLine;

/* The lines of a `nasm -l` listing that emit something, in the order they first appear. A
   line that emits more than one listing row (long data, `times`) counts the bytes of the
   rows that follow on. */
Vec dos_srcmap_parse_listing(Arena *arena, Str text);       /* of DosListingLine */

typedef struct {
    Str name;
    uint64_t value;
} DosMapEntry;

/* From the `[map all]` file of `nasm -f bin`: each section's start, and each symbol's
   virtual address. A name listed twice keeps its first place and its last value. */
typedef struct {
    Vec sections;               /* DosMapEntry */
    Vec symbols;                /* DosMapEntry */
} DosNasmMap;

DosNasmMap dos_srcmap_parse_map(Arena *arena, Str text);

/* ------------------------------------------------------------------ the map */

typedef struct {
    int unit;                   /* which source unit (object) */
    int statement;              /* its statement index, for the symbol table */
    Str section;
    uint64_t offset;            /* within the section */
    uint64_t size;
    Str file;                   /* the original source, as an absolute path */
    int line;                   /* in that file */
    Str text;                   /* the source line, trimmed */
} DosSourceLine;

typedef struct {
    int unit;
    Str section;
    uint64_t address;
} DosSectionBase;

typedef struct {
    Arena *arena;
    Vec lines;                  /* DosSourceLine, in the order added */
    Vec bases;                  /* DosSectionBase */
    Vec symbols;                /* DosMapEntry: name -> linear address, in the order set */
    Map symbol_index;           /* name -> index + 1 */
    /* The lines that have an address, by address (dos_srcmap_reindex). */
    uint64_t *sorted_addresses;
    const DosSourceLine **sorted_lines;
    size_t sorted_count;
} DosSourceMap;

void dos_srcmap_init(DosSourceMap *map, Arena *arena);

void dos_srcmap_add_line(DosSourceMap *map, const DosSourceLine *line);

/* Where (unit, section) starts; replaces an earlier base. */
void dos_srcmap_set_base(DosSourceMap *map, int unit, Str section, uint64_t address);

/* A symbol's address: _set replaces; _set_default keeps an address already set. */
void dos_srcmap_set_symbol(DosSourceMap *map, Str name, uint64_t address);
void dos_srcmap_set_symbol_default(DosSourceMap *map, Str name, uint64_t address);

/* The layout of a .COM (unit 0) from its NASM map, loaded at `segment`. */
void dos_srcmap_set_com_layout(DosSourceMap *map, const DosNasmMap *nasm_map, uint16_t segment);

/* The layout of an .EXE from its link: each object's segments and the public symbols, with
   the image loaded at `load_segment`. */
void dos_srcmap_set_exe_layout(DosSourceMap *map, const DosOmfLink *link,
                               uint16_t load_segment);

/* Rebuilds the search by address. Call it after the lines and bases change. */
void dos_srcmap_reindex(DosSourceMap *map);

/* The line whose bytes include `address`, or nullptr. */
const DosSourceLine *dos_srcmap_lookup(const DosSourceMap *map, uint64_t address);

/* A line's address; false when its section has no base. */
bool dos_srcmap_address(const DosSourceMap *map, const DosSourceLine *line, uint64_t *address);

/* The addresses of a source line (`file` absolute), sorted and without repeats. Paths are
   compared as Windows does: case and separator do not matter. */
Vec dos_srcmap_addresses_for(Arena *arena, const DosSourceMap *map, Str file, int line);

typedef struct {
    int line;
    Vec addresses;              /* uint64_t, in the order the lines were added */
} DosLineAddresses;

/* Every line of `file` that has code, with its addresses, in the order first found. */
Vec dos_srcmap_lines_of(Arena *arena, const DosSourceMap *map, Str file);

bool dos_srcmap_symbol_address(const DosSourceMap *map, Str name, uint64_t *address);

/* The nearest symbol at or before `address` (to name functions on the stack), skipping
   NASM's special `..` names; an empty Str when there is none. */
Str dos_srcmap_symbol_at(const DosSourceMap *map, uint64_t address);

/* The first line address in [start, end], for starting a disassembly on an instruction
   boundary; false when there is none. */
bool dos_srcmap_first_address_in(const DosSourceMap *map, uint64_t start, uint64_t end,
                                 uint64_t *address);
