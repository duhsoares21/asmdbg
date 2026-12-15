/*
 * analysis/abi.c — the register tables of System V (AMD64 psABI, section 3.2) and Win64
 * (Microsoft's "x64 calling convention").
 */
#include "analysis/abi.h"

constexpr RegSet ONE = 1;
constexpr RegSet XMM0_TO_5 = (RegSet)0x003F << REG_XMM0;
constexpr RegSet XMM6_TO_15 = (RegSet)0xFFC0 << REG_XMM0;

const Abi ABI_SYSV = {
    .name = "sysv",
    .integer_arguments = { REG_RDI, REG_RSI, REG_RDX, REG_RCX, REG_R8, REG_R9 },
    .integer_argument_count = 6,
    .float_arguments = { REG_XMM0, REG_XMM0 + 1, REG_XMM0 + 2, REG_XMM0 + 3, REG_XMM0 + 4,
                         REG_XMM0 + 5, REG_XMM0 + 6, REG_XMM0 + 7 },
    .float_argument_count = 8,
    .is_positional = false,
    .caller_saved = ONE << REG_RAX | ONE << REG_RCX | ONE << REG_RDX | ONE << REG_RSI
                    | ONE << REG_RDI | ONE << REG_R8 | ONE << REG_R9 | ONE << REG_R10
                    | ONE << REG_R11 | XMM0_TO_5 | XMM6_TO_15,
    .callee_saved = ONE << REG_RBX | ONE << REG_RBP | ONE << REG_R12 | ONE << REG_R13
                    | ONE << REG_R14 | ONE << REG_R15,
    .shadow_space = 0,
};

const Abi ABI_WIN64 = {
    .name = "win64",
    .integer_arguments = { REG_RCX, REG_RDX, REG_R8, REG_R9 },
    .integer_argument_count = 4,
    .float_arguments = { REG_XMM0, REG_XMM0 + 1, REG_XMM0 + 2, REG_XMM0 + 3 },
    .float_argument_count = 4,
    .is_positional = true,
    .caller_saved = ONE << REG_RAX | ONE << REG_RCX | ONE << REG_RDX | ONE << REG_R8
                    | ONE << REG_R9 | ONE << REG_R10 | ONE << REG_R11 | XMM0_TO_5,
    .callee_saved = ONE << REG_RBX | ONE << REG_RBP | ONE << REG_RDI | ONE << REG_RSI
                    | ONE << REG_R12 | ONE << REG_R13 | ONE << REG_R14 | ONE << REG_R15
                    | XMM6_TO_15,
    .shadow_space = 32,
};

RegSet abi_return_registers(void) {
    return ONE << REG_RAX | ONE << REG_XMM0;
}

const Abi *abi_find(Str name) {
    if (str_equal(name, STR_LIT("sysv"))) {
        return &ABI_SYSV;
    }
    if (str_equal(name, STR_LIT("win64"))) {
        return &ABI_WIN64;
    }
    return nullptr;
}

void abi_argument_registers(const Abi *abi, const bool *is_float, size_t count, int *registers) {
    int next_integer = 0;
    int next_float = 0;
    for (size_t k = 0; k < count; k++) {
        if (abi->is_positional) {
            const int *slots = is_float[k] ? abi->float_arguments : abi->integer_arguments;
            int slot_count = is_float[k] ? abi->float_argument_count
                                         : abi->integer_argument_count;
            registers[k] = (int)k < slot_count ? slots[k] : REG_NONE;
        } else if (is_float[k]) {
            registers[k] = next_float < abi->float_argument_count
                               ? abi->float_arguments[next_float] : REG_NONE;
            next_float += 1;
        } else {
            registers[k] = next_integer < abi->integer_argument_count
                               ? abi->integer_arguments[next_integer] : REG_NONE;
            next_integer += 1;
        }
    }
}

RegSet abi_argument_set(const Abi *abi) {
    RegSet set = 0;
    for (int i = 0; i < abi->integer_argument_count; i++) {
        set |= ONE << abi->integer_arguments[i];
    }
    for (int i = 0; i < abi->float_argument_count; i++) {
        set |= ONE << abi->float_arguments[i];
    }
    return set;
}
