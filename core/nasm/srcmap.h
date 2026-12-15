/*
 * nasm/srcmap.h — the map between addresses of a running program and lines of its .asm
 * sources.
 *
 * NASM writes no line information a debugger can use for .asm files on Windows (only
 * CodeView, which gdb does not read) and none at all for DOS programs. The map is built
 * instead from a listing (nasm/listing): each instruction line of a unit, with its section
 * and its offset there. What is left is where each (unit, section) starts in memory, which
 * whoever runs the program knows: the DOS emulator from its own layout (dos/srcmap), the gdb
 * session from the address gdb gives for a label of the section (gdb/srcmap).
 *
 * The map answers "which line is at this address" and "which addresses does this line
 * have", and keeps the addresses of named symbols. Because everything rests on the listing
 * matching the program, nasm_srcmap_verify compares the listed bytes with the program's
 * memory and drops sections that disagree: a breakpoint placed from a wrong map lands in the
 * middle of an instruction, and the int3 written there breaks the program.
 *
 * Addresses are 64-bit numbers: linear addresses for DOS, virtual addresses for gdb.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"

/* ------------------------------------------------------------------ names with addresses */

typedef struct {
    Str name;
    uint64_t value;
} NasmNamedAddress;

/* Names with addresses, where a name set twice keeps its first place and its last value
   (a Python dict). The names are copied into the arena. */
typedef struct {
    Arena *arena;
    Vec entries;                /* NasmNamedAddress, in the order first set */
    Map index;                  /* name -> index + 1 */
} NasmAddressList;

void nasm_address_list_init(NasmAddressList *list, Arena *arena);
void nasm_address_list_put(NasmAddressList *list, Str name, uint64_t value);
bool nasm_address_list_get(const NasmAddressList *list, Str name, uint64_t *value);

/* ------------------------------------------------------------------ the map */

typedef struct {
    int unit;                   /* which source unit (object) */
    int statement;              /* its statement index, for the symbol table */
    Str section;
    uint64_t offset;            /* within the section */
    uint64_t size;
    /* The `size` bytes the listing shows, -1 where a relocation goes (the linker fills it
       in); nullptr when the listing did not show them all. */
    const int16_t *code;
    Str file;                   /* the original source, as an absolute path */
    int line;                   /* in that file */
    Str text;                   /* the source line, trimmed */
} NasmSourceLine;

typedef struct {
    int unit;
    Str section;
    uint64_t address;
} NasmSectionBase;

/* A (unit, section) whose bytes in the program differ from its listing. */
typedef struct {
    int unit;
    Str section;
} NasmMismatch;

typedef struct {
    Arena *arena;
    Vec lines;                  /* NasmSourceLine, in the order added */
    Vec bases;                  /* NasmSectionBase */
    NasmAddressList symbols;    /* name -> address, in the order set */
    Vec mismatches;             /* NasmMismatch, from nasm_srcmap_verify */
    /* The lines that have an address, by address (nasm_srcmap_reindex). */
    uint64_t *sorted_addresses;
    const NasmSourceLine **sorted_lines;
    size_t sorted_count;
} NasmSourceMap;

void nasm_srcmap_init(NasmSourceMap *map, Arena *arena);

/* Adds a copy of `line` (its texts and code copied into the map's arena). */
void nasm_srcmap_add_line(NasmSourceMap *map, const NasmSourceLine *line);

/* Where (unit, section) starts; replaces an earlier base. */
void nasm_srcmap_set_base(NasmSourceMap *map, int unit, Str section, uint64_t address);

/* A symbol's address: _set replaces; _set_default keeps an address already set. */
void nasm_srcmap_set_symbol(NasmSourceMap *map, Str name, uint64_t address);
void nasm_srcmap_set_symbol_default(NasmSourceMap *map, Str name, uint64_t address);

/* Rebuilds the search by address. Call it after the lines and bases change. */
void nasm_srcmap_reindex(NasmSourceMap *map);

/* Reads `size` bytes of the program at `address` into `bytes`; false when it cannot. */
typedef bool (*NasmReadMemory)(void *context, uint64_t address, size_t size, uint8_t *bytes);

/* Compares the fixed bytes of every line with the program's memory, one read per (unit,
   section), and removes the base of each section that differs (it goes to `mismatches`).
   A section whose memory cannot be read is left as it is. Reindexes the map. */
void nasm_srcmap_verify(NasmSourceMap *map, NasmReadMemory read, void *context);

/* Whether `file`:`line` has code in a section that nasm_srcmap_verify removed. */
bool nasm_srcmap_is_mismatched_line(const NasmSourceMap *map, Str file, int line);

/* The line whose bytes include `address`, or nullptr. */
const NasmSourceLine *nasm_srcmap_lookup(const NasmSourceMap *map, uint64_t address);

/* A line's address; false when its section has no base. */
bool nasm_srcmap_address(const NasmSourceMap *map, const NasmSourceLine *line,
                         uint64_t *address);

/* The addresses of a source line (`file` absolute), sorted and without repeats. Paths are
   compared as Windows does: case and separator do not matter. */
Vec nasm_srcmap_addresses_for(Arena *arena, const NasmSourceMap *map, Str file, int line);

typedef struct {
    int line;
    Vec addresses;              /* uint64_t, in the order the lines were added */
} NasmLineAddresses;

/* Every line of `file` that has code, with its addresses, in the order first found. */
Vec nasm_srcmap_lines_of(Arena *arena, const NasmSourceMap *map, Str file);

bool nasm_srcmap_symbol_address(const NasmSourceMap *map, Str name, uint64_t *address);

/* The nearest symbol at or before `address` (to name functions on the stack), skipping
   NASM's special `..` names; an empty Str when there is none. */
Str nasm_srcmap_symbol_at(const NasmSourceMap *map, uint64_t address);

/* The first line address in [start, end], for starting a disassembly on an instruction
   boundary; false when there is none. */
bool nasm_srcmap_first_address_in(const NasmSourceMap *map, uint64_t start, uint64_t end,
                                  uint64_t *address);
