/*
 * analysis/abi.h — the two x86-64 calling conventions: System V and Win64.
 *
 * A convention says where arguments go, which registers a function may destroy (caller-
 * saved) and which it must give back unchanged (callee-saved), and how much room the caller
 * leaves on the stack for the callee (Win64's 32-byte shadow space). The project settings say
 * which convention each call uses: external calls the default one, the project's own asm
 * functions the internal one, and [[abi_rule]] entries pick one by name.
 */
#pragma once

#include <stddef.h>

#include "analysis/regset.h"
#include "base/str.h"

typedef struct {
    const char *name;           /* "sysv" or "win64", as the settings write it */
    int integer_arguments[6];   /* families, in argument order */
    int integer_argument_count;
    int float_arguments[8];
    int float_argument_count;
    /* Win64: the n-th argument always uses the n-th slot, integer or xmm; System V counts
       integer and float arguments separately. */
    bool is_positional;
    RegSet caller_saved;
    RegSet callee_saved;
    int shadow_space;           /* bytes */
} Abi;

extern const Abi ABI_SYSV;
extern const Abi ABI_WIN64;

/* rax and xmm0: where results come back, in both conventions. */
RegSet abi_return_registers(void);

/* The convention called `name`, or nullptr. */
const Abi *abi_find(Str name);

/* The register of each argument, given which ones are floats: REG_NONE for an argument
   that goes on the stack. `registers` has room for `count` entries. */
void abi_argument_registers(const Abi *abi, const bool *is_float, size_t count, int *registers);

/* The integer and float argument registers together. */
RegSet abi_argument_set(const Abi *abi);
