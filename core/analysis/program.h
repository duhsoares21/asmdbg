/*
 * analysis/program.h — the whole project as the rules see it: its units, the code of each
 * section in order, its functions, and where each jump and call goes.
 *
 * A function (as the catalog defines it) is a non-local label in a code section that is
 * called, declared global, an entry point, or an orphan: the instruction before it does not
 * fall into it and the function before it does not jump to it. The owner of a label or an
 * instruction is the function whose start comes before it in the source (same unit and
 * section).
 *
 * Statements are named by their index in the unit's table; PROGRAM_NONE stands for "none".
 * Everything lives in the arena given to program_init.
 */
#pragma once

#include <stdint.h>

#include "analysis/finding.h"
#include "analysis/project.h"
#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"
#include "nasm/symbols.h"

constexpr size_t PROGRAM_NONE = SIZE_MAX;

/* Why a label is a function; a function may have several reasons. */
typedef enum : uint8_t {
    FUNCTION_CALLED = 1,
    FUNCTION_GLOBAL = 2,
    FUNCTION_ENTRY = 4,
    FUNCTION_ORPHAN = 8,
} FunctionReason;

typedef struct {
    size_t index;               /* in Program.functions: rules keep arrays by function */
    size_t unit;
    Str name;
    size_t label;               /* the statement of its label */
    size_t entry;               /* its first instruction, or PROGRAM_NONE */
    NasmPosition site;
    uint8_t reasons;            /* FunctionReason bits */
} Function;

/* The labels and operations of a code section, in source order (equ left out). */
typedef struct {
    Str name;
    Vec statements;             /* size_t */
} ProgramSection;

/* Where a statement sits among the code: PROGRAM_NONE for the section when it is not in a
   code section (data, equ). */
typedef struct {
    size_t section;             /* in ProgramUnit.sections */
    size_t position;            /* in that section's statements */
} ProgramPlace;

typedef struct {
    size_t index;
    const NasmSymbolTable *table;
    Vec sections;               /* ProgramSection, in order of their first statement */
    ProgramPlace *places;       /* one per statement */
    const Function **owners;    /* one per statement: its function, or nullptr */
    bool *is_jump_target;       /* one per statement: a jmp or jcc of the unit goes there */
} ProgramUnit;

typedef struct {
    Arena *arena;
    const Project *project;
    Vec units;                  /* ProgramUnit */
    Map global_definitions;     /* name -> size_t *: the first unit that defines a global */
    Vec functions;              /* Function *, in the order they were found */
    Map function_index;         /* "unit:name" -> Function */
} Program;

typedef enum : uint8_t {
    TARGET_FUNCTION,
    TARGET_LABEL,
    TARGET_EXTERNAL,            /* also a data symbol that is called */
    TARGET_INDIRECT,            /* through a register or memory, or no operand */
} TargetKind;

/* Where a call or jump goes. */
typedef struct {
    TargetKind kind;
    Str name;                   /* empty for indirect */
    const Function *function;   /* TARGET_FUNCTION */
    size_t unit;                /* TARGET_FUNCTION and TARGET_LABEL, else PROGRAM_NONE */
    size_t statement;           /* the first instruction there, or PROGRAM_NONE */
} Target;

/* Builds the program from the symbol tables of its units (NasmSymbolTable), in order. */
void program_init(Program *program, Arena *arena, const Project *project, const Vec *tables);

/* Loads the project's units (nasm -E, parser, symbol table) and builds the program. */
[[nodiscard]] bool program_load(Program *program, Arena *arena, const Project *project,
                                Str toolchain_nasm, Error *error);

const ProgramUnit *program_unit(const Program *program, size_t unit);
const NasmStatement *program_statement(const Program *program, size_t unit, size_t statement);

/* The instruction of a statement, or nullptr when it is something else. */
const NasmOperation *program_instruction(const Program *program, size_t unit,
                                         size_t statement);

/* The first instruction at `statement` or after it in its section; PROGRAM_NONE when data
   comes first or the section ends. */
size_t program_first_instruction_from(const Program *program, size_t unit, size_t statement);

/* The instruction after (before) the one at `statement`, in its section; PROGRAM_NONE when
   there is none or data comes between them. */
size_t program_next_instruction(const Program *program, size_t unit, size_t statement);
size_t program_previous_instruction(const Program *program, size_t unit, size_t statement);

/* The statement of the label `name` when it is a label in a code section of the unit. */
size_t program_code_label(const Program *program, size_t unit, Str name);

/* The unit that defines `name` as seen from `unit`: the unit itself, else the one that
   exports it; PROGRAM_NONE when it is external. */
size_t program_defined_in(const Program *program, size_t unit, Str name);

/* Whether some unit of the project defines `name`. */
bool program_is_internal(const Program *program, Str name);

/* The integer value of an expression of `unit` (numbers, equ, struc fields); false when it
   is not known or is an address. */
bool program_constant(const Program *program, size_t unit, const NasmExpr *expr,
                      int64_t *value);

/* The name a call or jump goes to directly (its operand is a symbol); empty otherwise. */
Str program_branch_symbol(const NasmOperation *instruction);

Target program_target(const Program *program, size_t unit, const NasmOperation *instruction);

/* The function that starts at the label `name` of `unit`, or nullptr. */
const Function *program_function(const Program *program, size_t unit, Str name);

/* The function whose start comes before `statement` in its section, or nullptr. */
const Function *program_owner(const Program *program, size_t unit, size_t statement);

/* A finding at a statement, in the function that owns it (or `fallback` when no function
   does; nullptr: none). */
Finding *program_finding(const Program *program, const char *rule, size_t unit,
                         size_t statement, Str message, const Function *fallback);

/* Where to report something about a statement: its file relative to the project root,
   with '/', and its line. */
FindingLocation program_location(const Program *program, NasmPosition site);
NasmPosition program_site(const Program *program, size_t unit, size_t statement);
