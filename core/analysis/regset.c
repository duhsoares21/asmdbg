/*
 * analysis/regset.c — register families by number, and their names.
 */
#include "analysis/regset.h"

static const char *const NAMES[REG_FAMILY_COUNT] = {
    "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
    "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
    "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
    "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
    "xmm16", "xmm17", "xmm18", "xmm19", "xmm20", "xmm21", "xmm22", "xmm23",
    "xmm24", "xmm25", "xmm26", "xmm27", "xmm28", "xmm29", "xmm30", "xmm31",
};

/* Positions in NAMES, in the order of their names (worked out once from NAMES). */
static const uint8_t BY_NAME[REG_FAMILY_COUNT] = {
    10, 11, 12, 13, 14, 15, 8, 9, 0, 5, 3, 1, 7, 2, 6, 4,
    16, 17, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 18, 36, 37, 38,
    39, 40, 41, 42, 43, 44, 45, 19, 46, 47, 20, 21, 22, 23, 24, 25,
};

int regset_family(const NasmRegister *reg) {
    switch (reg->bank) {
    case NASM_BANK_GPR:
    case NASM_BANK_XMM:
    case NASM_BANK_YMM:
    case NASM_BANK_ZMM:
        return regset_family_named(nasm_register_family(reg));
    default:
        return REG_NONE;
    }
}

int regset_family_named(Str name) {
    for (int family = 0; family < REG_FAMILY_COUNT; family++) {
        if (str_equal(name, str_from_cstr(NAMES[family]))) {
            return family;
        }
    }
    return REG_NONE;
}

Str regset_name(int family) {
    return str_from_cstr(NAMES[family]);
}

RegSet regset_of(int family) {
    return (RegSet)1 << family;
}

bool regset_has(RegSet set, int family) {
    return (set >> family) & 1;
}

int regset_by_name(int position) {
    return BY_NAME[position];
}
