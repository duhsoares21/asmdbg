/*
 * nasm/registers.h — the x86 register names NASM accepts, and what each one is.
 *
 * The parser needs to tell `rax` from a label called `raxes`, and the analysis needs to know
 * that `al`, `ah`, `ax` and `eax` are all parts of `rax`. A register name is recognized by
 * its shape ("r" + number + "d", "xmm" + number...) rather than looked up in a table: the
 * shapes are few and regular, and reading them is shorter than reading 300 entries.
 */
#pragma once

#include <stdint.h>

#include "base/str.h"

typedef enum : uint8_t {
    NASM_BANK_GPR,          /* general purpose: rax..r15 and their parts */
    NASM_BANK_XMM,
    NASM_BANK_YMM,
    NASM_BANK_ZMM,
    NASM_BANK_MASK,         /* AVX-512 k0..k7 */
    NASM_BANK_SEGMENT,
    NASM_BANK_X87,          /* st, st0..st7 */
    NASM_BANK_MMX,
    NASM_BANK_CONTROL,      /* cr0..cr15 */
    NASM_BANK_DEBUG,        /* dr0..dr15 */
    NASM_BANK_IP,           /* rip, only inside [rel] addressing */
} NasmRegisterBank;

typedef struct {
    char name[8];           /* lower case, '\0'-terminated */
    /* The register this one is part of: the 64-bit name for general purpose registers
       (al, ah, ax, eax -> rax), xmmN for ymmN and zmmN, st0 for st; otherwise the name. */
    char family[8];
    NasmRegisterBank bank;
    uint16_t width;         /* bits */
    bool is_high;           /* ah, bh, ch, dh: the second byte of the family */
} NasmRegister;

/* Recognizes a register name, in any case; false when `name` is not one. */
bool nasm_register_find(Str name, NasmRegister *reg);

Str nasm_register_name(const NasmRegister *reg);
Str nasm_register_family(const NasmRegister *reg);

/* The bank's name as the analysis reports use it: "gpr", "xmm", "seg", "ctrl"... */
Str nasm_register_bank_name(NasmRegisterBank bank);
