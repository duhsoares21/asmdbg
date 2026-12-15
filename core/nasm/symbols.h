/*
 * nasm/symbols.h — the symbol table of a unit: sections, offsets of data, sizes, strucs.
 *
 * The statements are walked in `nasm -E` order, as the assembler does:
 * - there is a current section (.text at first) and an offset in each one; [absolute N]
 *   opens an absolute block (how `struc` is written) whose labels are constants;
 * - data (d*, res*, with times) has an exact size. Code is not encoded: after the first
 *   instruction (except `nop`, 1 byte, which `align` emits) the section's offset becomes
 *   unknown, and later code labels only record their section and order;
 * - `equ` is computed where it is defined ($ included); one that refers to a symbol defined
 *   later is computed at the end.
 *
 * Size of a symbol (the rule the catalog relies on): the bytes up to the next non-local
 * label of the same section, or the end of the section. Local labels (.x) inside data do
 * not end their parent; a local label's own size runs to the next label of any kind. The
 * special `..@` labels (istruc, macro locals) are not boundaries. A label with no bytes of
 * its own (another label at the same offset right after it) is an alias: its size counts
 * from the first label at a higher offset (`level_1_tiles_end:` followed by
 * `level_2_tiles:` gets the size of the latter).
 *
 * Everything lives in the arena given to nasm_build_symbols.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"
#include "nasm/eval.h"
#include "nasm/parser.h"
#include "nasm/preprocess.h"

/* The section name of absolute symbols: equ constants, struc fields ("*abs*"). */
extern const Str NASM_ABSOLUTE_SECTION;

typedef struct {
    Str name;
    bool is_nobits;             /* .bss, .tbss: takes no room in the file */
    bool has_code;
    bool has_size;              /* false when the section has code: offsets were not computed */
    int64_t size;
} NasmSection;

typedef enum : uint8_t {
    NASM_SYMBOL_LABEL,
    NASM_SYMBOL_EQU,
    NASM_SYMBOL_EXTERN,
    NASM_SYMBOL_COMMON,
} NasmSymbolKind;

typedef enum : uint8_t {
    NASM_VISIBILITY_LOCAL,
    NASM_VISIBILITY_GLOBAL,
    NASM_VISIBILITY_EXTERN,
} NasmVisibility;

typedef struct {
    Str name;
    NasmSymbolKind kind;
    /* The section, NASM_ABSOLUTE_SECTION for constants, or empty for extern and common. */
    Str section;
    bool has_value;             /* false: not known (a code label) */
    int64_t value;              /* the offset in the section, or the constant */
    NasmPosition site;
    size_t statement;           /* index of the statement that defines it */
    NasmVisibility visibility;
    bool is_local;              /* label .x */
    bool is_special;            /* label ..@x or ..x */
    bool has_size;
    int64_t size;
    /* Bytes per element of the first data or reservation after the label (db 1, dd 4);
       0 when none followed (code). */
    int unit;
} NasmSymbol;

/* A label with a value in a real section and a data element size. */
bool nasm_symbol_is_data(const NasmSymbol *symbol);

typedef struct {
    Str name;                   /* without the dot: `x` of SDL_FRect.x */
    int64_t offset;
    int64_t size;
    int unit;                   /* resb 1, resd 4...; 0 when unknown */
    NasmPosition site;
} NasmField;

typedef struct {
    Str name;
    int64_t size;
    Vec fields;                 /* NasmField, by offset */
    NasmPosition site;
} NasmStruc;

/* Where a statement sits: its section and its offset there, if known. */
typedef struct {
    Str section;
    bool has_offset;
    int64_t offset;
} NasmPlacement;

typedef struct {
    size_t statement;
    Str reason;
} NasmUnresolved;

typedef struct {
    Str name;
    NasmPosition site;
} NasmRedefinition;

typedef struct {
    const NasmPreprocessed *preprocessed;
    Vec statements;             /* NasmStatement */
    Map sections;               /* name -> NasmSection, in order of first use */
    Map symbols;                /* name -> NasmSymbol, in order of definition */
    Map strucs;                 /* name -> NasmStruc */
    Map globals;                /* name -> NasmPosition of the first `global` */
    Map externs;                /* name -> NasmPosition of the first `extern` */
    Vec placement;              /* NasmPlacement, one per statement */
    Vec unresolved;             /* NasmUnresolved: what could not be computed, and why */
    Vec redefinitions;          /* NasmRedefinition: a name defined again with another value */
} NasmSymbolTable;

/* Walks the statements of a preprocessed unit and builds its table. `preprocessed` is only
   kept in the table for its users; it may be nullptr for statements made some other way. */
void nasm_build_symbols(Arena *arena, const NasmPreprocessed *preprocessed, Vec statements,
                        NasmSymbolTable *table);

/* The whole front end for one unit: `nasm -E`, the parser and the symbol table. */
[[nodiscard]] bool nasm_load_unit(Arena *arena, const NasmUnit *unit, NasmSymbolTable *table,
                                  Error *error);

/* The value of a symbol for nasm_expr_evaluate (a NasmLookup; `context` is the table):
   false for unknown, extern and common symbols and code labels without an offset. */
bool nasm_symbol_lookup(void *context, Str name, NasmValue *value);

/* The integer value of a symbol (an equ, a struc field, an absolute label). */
bool nasm_symbol_constant(const NasmSymbolTable *table, Str name, int64_t *value);
