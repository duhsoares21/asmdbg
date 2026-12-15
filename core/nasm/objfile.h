/*
 * nasm/objfile.h — the symbol table of an object NASM wrote (COFF for win64, ELF64).
 *
 * The object is the assembler's final word: the section and value of every label
 * (including local .x labels, `..@` labels and equ and struc constants, which NASM writes
 * as local symbols) and the size of each section. The gdb source map (gdb/srcmap) takes from
 * it the labels whose run-time address tells where each section was loaded.
 *
 * Only what is needed is read: section names and sizes, and symbols with their section and
 * value. Section symbols, file symbols and NASM's ".absolut" are skipped, as is anything
 * not in a section, absolute or undefined (debug and common symbols).
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"

/* The section names of symbols that are not in a section. */
extern const Str NASM_OBJECT_ABSOLUTE;     /* "*abs*": a constant */
extern const Str NASM_OBJECT_UNDEFINED;    /* "*und*": an extern */

typedef struct {
    Str name;
    uint64_t size;
} NasmObjectSection;

typedef struct {
    Str name;
    Str section;                /* a section name, NASM_OBJECT_ABSOLUTE or _UNDEFINED */
    uint64_t value;
    bool is_global;             /* defined here and exported */
} NasmObjectSymbol;

typedef struct {
    Vec sections;               /* NasmObjectSection, in file order; a repeated name once */
    Vec symbols;                /* NasmObjectSymbol, in file order; a repeated name keeps its
                                   first place and its last section and value */
    Map symbol_index;           /* name -> index + 1 */
} NasmObject;

/* Reads the object in `data` (ELF64 when it starts with \x7fELF, COFF otherwise). Names
   point into `data` or `arena`. Fails when the file is cut short. */
[[nodiscard]] bool nasm_object_read(Arena *arena, Str data, NasmObject *object, Error *error);
