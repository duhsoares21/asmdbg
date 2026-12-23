/*
 * timeflow/gas_text.h — reading the assembly gcc writes with `-S -masm=intel` (GNU as,
 * .intel_syntax noprefix) for the TimeFlow instrumentation of C units (phase FX4a).
 *
 * Only what the instrumentation needs: the kind of each line (label, directive,
 * instruction), and each instruction rewritten in NASM syntax, so that the NASM parser and
 * the classification of timeflow/x64_emit.h read it as they read a NASM unit, and so that
 * the static analysis can read the unit (timeflow/gas_instrument.h writes that text).
 *
 * The rewriting covers the forms gcc writes: size keywords (`DWORD PTR`), displacements in
 * front of the brackets (`-4[rbp]`, `"balls"[rip+8]`), quoted symbol names, `.L` labels
 * (which would be NASM local labels: they become `..@L`), string instructions with their
 * implicit operands written out (`rep stosq QWORD PTR es:[rdi], rax`), `st(1)`, `OFFSET`,
 * `movabs`. A name that is a NASM reserved word gets a '$'.
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    GAS_LINE_BLANK,
    GAS_LINE_COMMENT,           /* # or / ... (gcc's /APP and /NO_APP, or #APP and #NO_APP,
                                   around inline asm) */
    GAS_LINE_LABEL,
    GAS_LINE_DIRECTIVE,
    GAS_LINE_INSTRUCTION,
} GasLineKind;

typedef struct {
    GasLineKind kind;
    Str text;                   /* the line, without a final \r */
    Str name;                   /* LABEL: the name, unquoted; DIRECTIVE: ".loc", ".section"... */
    Str args;                   /* DIRECTIVE: the rest of the line, trimmed */
} GasLine;

GasLine gas_read_line(Str text);

/* The arguments of a directive or the operands of an instruction: split at the commas that
   are outside quotes, brackets and parentheses, each trimmed. */
Vec gas_split(Arena *arena, Str text);                                     /* Str */

/* A string argument without its quotes (as written, escapes kept). */
Str gas_unquote(Str text);

/* Bytes of the string literals of an .ascii argument list (escapes count as one). */
size_t gas_string_bytes(Str args);

/* A symbol name as NASM must read it ("name" unquoted; .L... -> ..@L...; '$' before a
   reserved word). */
Str gas_nasm_name(Arena *arena, Str name);

typedef struct {
    Str nasm;                   /* the instruction in NASM syntax */
    Vec operands;               /* Str: gcc's operands as written */
} GasInstruction;

/* `text` (an instruction line) in NASM syntax. With `for_analysis`, a load of the address
   of an external variable through gcc's .refptr pointer is written as the lea of the
   variable, so the analysis sees which variable the code reaches. */
GasInstruction gas_translate(Arena *arena, Str text, bool for_analysis);

/* A memory operand of gcc without its size keyword: what lea takes. */
Str gas_address(Str operand);
