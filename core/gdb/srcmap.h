/*
 * gdb/srcmap.h — the .asm source map of an x86-64 program run under gdb.
 *
 * On Windows NASM writes only CodeView line information, which gdb does not read, so gdb
 * alone shows no .asm lines. Each unit is assembled again from its `nasm -E` text with a
 * listing (nasm/listing), which gives every instruction line its section and offset, and
 * the object of that assembly gives the labels with their sections and offsets
 * (nasm/objfile). Once the program is loaded, gdb tells the address of a label of each
 * section, and the section's base is that address minus the label's offset. Global labels
 * are asked first: their names are unique in the program.
 *
 * After the bases are known the map is checked against the program's bytes
 * (nasm_srcmap_verify): a source changed after the build would put breakpoints in the middle
 * of instructions.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"
#include "nasm/objfile.h"
#include "nasm/srcmap.h"
#include "nasm/symbols.h"

typedef struct {
    NasmSourceMap map;
    NasmObject *objects;        /* one per unit: the labels of its assembly */
    size_t unit_count;
} GdbSourceMap;

/* Builds the map of the units whose symbol tables are `tables` (unit k is tables[k]).
   Everything lives in `arena`. Fails when a unit cannot be assembled (nasm's message). */
[[nodiscard]] bool gdb_srcmap_build(Arena *arena, const NasmSymbolTable *tables, size_t count,
                                    GdbSourceMap *map, Error *error);

/* The run-time address of a symbol; false when the program does not know it. */
typedef bool (*GdbAddressOf)(void *context, Str name, uint64_t *address);

/* Sets the base of each (unit, section) that has code from the first of its labels whose
   address is known (globals first, then names that are not NASM's `..` ones, then by name),
   and reindexes the map. */
void gdb_srcmap_resolve(GdbSourceMap *map, GdbAddressOf address_of, void *context);
