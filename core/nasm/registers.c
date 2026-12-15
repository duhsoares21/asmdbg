/*
 * nasm/registers.c — recognizing register names by their shape. See registers.h.
 */
#include "nasm/registers.h"

#include <stdio.h>
#include <string.h>

static void fill(NasmRegister *reg, const char *name, const char *family, NasmRegisterBank bank,
                 uint16_t width, bool is_high) {
    snprintf(reg->name, sizeof reg->name, "%s", name);
    snprintf(reg->family, sizeof reg->family, "%s", family);
    reg->bank = bank;
    reg->width = width;
    reg->is_high = is_high;
}

/* The number at the end of a name such as "xmm12", written the way NASM spells registers:
   decimal, no leading zero, below `limit`. */
static bool register_number(const char *digits, int limit, int *number) {
    size_t length = strlen(digits);
    if (length == 0 || length > 2 || (length == 2 && digits[0] == '0')) {
        return false;
    }
    int value = 0;
    for (size_t i = 0; i < length; i++) {
        if (digits[i] < '0' || digits[i] > '9') {
            return false;
        }
        value = value * 10 + (digits[i] - '0');
    }
    *number = value;
    return value < limit;
}

/* "rax", "eax", "ax", "al", "ah", and the same for b, c and d. */
static bool find_legacy(const char *name, NasmRegister *reg) {
    static const char letters[] = "abcd";
    size_t length = strlen(name);
    for (int i = 0; i < 4; i++) {
        char letter = letters[i];
        char family[4] = { 'r', letter, 'x', '\0' };
        if (length == 3 && name[1] == letter && name[2] == 'x' && (name[0] == 'r' || name[0] == 'e')) {
            fill(reg, name, family, NASM_BANK_GPR, name[0] == 'r' ? 64 : 32, false);
            return true;
        }
        if (length == 2 && name[0] == letter && (name[1] == 'x' || name[1] == 'l' || name[1] == 'h')) {
            fill(reg, name, family, NASM_BANK_GPR, name[1] == 'x' ? 16 : 8, name[1] == 'h');
            return true;
        }
    }
    return false;
}

/* "rsi", "esi", "si", "sil", and the same for di, sp and bp. */
static bool find_pointer(const char *name, NasmRegister *reg) {
    static const char *const pairs[] = { "si", "di", "sp", "bp" };
    size_t length = strlen(name);
    for (int i = 0; i < 4; i++) {
        const char *pair = pairs[i];
        char family[4] = { 'r', pair[0], pair[1], '\0' };
        if (length == 3 && (name[0] == 'r' || name[0] == 'e') && strncmp(name + 1, pair, 2) == 0) {
            fill(reg, name, family, NASM_BANK_GPR, name[0] == 'r' ? 64 : 32, false);
            return true;
        }
        if (length == 2 && strcmp(name, pair) == 0) {
            fill(reg, name, family, NASM_BANK_GPR, 16, false);
            return true;
        }
        if (length == 3 && strncmp(name, pair, 2) == 0 && name[2] == 'l') {
            fill(reg, name, family, NASM_BANK_GPR, 8, false);
            return true;
        }
    }
    return false;
}

/* "r8" .. "r15", with the suffixes d (32 bits), w (16), b and l (8). */
static bool find_numbered_gpr(const char *name, NasmRegister *reg) {
    if (name[0] != 'r') {
        return false;
    }
    char digits[4] = { 0 };
    size_t length = strlen(name);
    char suffix = name[length - 1];
    bool has_suffix = suffix == 'd' || suffix == 'w' || suffix == 'b' || suffix == 'l';
    size_t digit_count = length - 1 - (has_suffix ? 1 : 0);
    if (digit_count == 0 || digit_count > 2) {
        return false;
    }
    memcpy(digits, name + 1, digit_count);
    int number;
    if (!register_number(digits, 16, &number) || number < 8) {
        return false;
    }
    char family[4];
    snprintf(family, sizeof family, "r%d", number);
    uint16_t width = !has_suffix ? 64 : suffix == 'd' ? 32 : suffix == 'w' ? 16 : 8;
    fill(reg, name, family, NASM_BANK_GPR, width, false);
    return true;
}

/* Names made of a prefix and a number: xmm0..31, k0..7, cr0..15... */
static bool find_prefixed(const char *name, NasmRegister *reg) {
    static const struct {
        const char *prefix;
        int limit;
        NasmRegisterBank bank;
        uint16_t width;
    } kinds[] = {
        { "xmm", 32, NASM_BANK_XMM, 128 },
        { "ymm", 32, NASM_BANK_YMM, 256 },
        { "zmm", 32, NASM_BANK_ZMM, 512 },
        { "mm", 8, NASM_BANK_MMX, 64 },
        { "st", 8, NASM_BANK_X87, 80 },
        { "k", 8, NASM_BANK_MASK, 64 },
        { "cr", 16, NASM_BANK_CONTROL, 64 },
        { "dr", 16, NASM_BANK_DEBUG, 64 },
    };
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
        size_t prefix_length = strlen(kinds[i].prefix);
        int number;
        if (strncmp(name, kinds[i].prefix, prefix_length) != 0
            || !register_number(name + prefix_length, kinds[i].limit, &number)) {
            continue;
        }
        char family[8];
        bool is_vector = kinds[i].bank == NASM_BANK_YMM || kinds[i].bank == NASM_BANK_ZMM;
        snprintf(family, sizeof family, "%s%d", is_vector ? "xmm" : kinds[i].prefix, number);
        fill(reg, name, family, kinds[i].bank, kinds[i].width, false);
        return true;
    }
    return false;
}

bool nasm_register_find(Str name, NasmRegister *reg) {
    char lower[8] = { 0 };
    if (name.length == 0 || name.length >= sizeof lower) {
        return false;
    }
    for (size_t i = 0; i < name.length; i++) {
        char c = name.data[i];
        lower[i] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    }

    static const char *const segments[] = { "es", "cs", "ss", "ds", "fs", "gs" };
    for (int i = 0; i < 6; i++) {
        if (strcmp(lower, segments[i]) == 0) {
            fill(reg, lower, lower, NASM_BANK_SEGMENT, 16, false);
            return true;
        }
    }
    if (strcmp(lower, "st") == 0) {
        fill(reg, lower, "st0", NASM_BANK_X87, 80, false);
        return true;
    }
    if (strcmp(lower, "rip") == 0) {
        fill(reg, lower, lower, NASM_BANK_IP, 64, false);
        return true;
    }
    return find_legacy(lower, reg) || find_pointer(lower, reg) || find_numbered_gpr(lower, reg)
           || find_prefixed(lower, reg);
}

Str nasm_register_name(const NasmRegister *reg) {
    return str_from_cstr(reg->name);
}

Str nasm_register_family(const NasmRegister *reg) {
    return str_from_cstr(reg->family);
}

Str nasm_register_bank_name(NasmRegisterBank bank) {
    switch (bank) {
    case NASM_BANK_GPR:
        return STR_LIT("gpr");
    case NASM_BANK_XMM:
        return STR_LIT("xmm");
    case NASM_BANK_YMM:
        return STR_LIT("ymm");
    case NASM_BANK_ZMM:
        return STR_LIT("zmm");
    case NASM_BANK_MASK:
        return STR_LIT("k");
    case NASM_BANK_SEGMENT:
        return STR_LIT("seg");
    case NASM_BANK_X87:
        return STR_LIT("x87");
    case NASM_BANK_MMX:
        return STR_LIT("mmx");
    case NASM_BANK_CONTROL:
        return STR_LIT("ctrl");
    case NASM_BANK_DEBUG:
        return STR_LIT("dbg");
    case NASM_BANK_IP:
        return STR_LIT("ip");
    }
    return STR_LIT("?");
}
