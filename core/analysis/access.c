/*
 * analysis/access.c — the lists of SIMD instructions by the width and alignment of their
 * memory operand.
 */
#include "analysis/access.h"

#include "analysis/mnemonics.h"

/* Scalar SSE/AVX: the data in memory is 4 or 8 bytes, whatever the xmm register. */
static const char *const SCALAR_4[] = {
    "movss", "addss", "subss", "mulss", "divss", "minss", "maxss", "sqrtss", "comiss", "ucomiss",
    "cvtss2sd", "cvtss2si", "cvttss2si", "movd", "rcpss", "rsqrtss", "vmovss", "vaddss",
    "vsubss", "vmulss", "vdivss", "vcomiss", "vucomiss", "insertps", "extractps", "vinsertps",
    "vextractps", "vbroadcastss", "roundss", "vminss", "vmaxss", "vsqrtss", "vcvtss2sd",
    "vcvtss2si", "vcvttss2si", "vmovd", "cmpss", "vcmpss", "pinsrd", "pextrd", "vpinsrd",
    "vpextrd", nullptr,
};
static const char *const SCALAR_8[] = {
    "movsd", "addsd", "subsd", "mulsd", "divsd", "minsd", "maxsd", "sqrtsd", "comisd", "ucomisd",
    "cvtsd2ss", "cvtsd2si", "cvttsd2si", "movq", "movlps", "movhps", "movlpd", "movhpd",
    "vmovsd", "vaddsd", "vsubsd", "vmulsd", "vdivsd", "vcomisd", "vucomisd", "vbroadcastsd",
    "movddup", "cvtps2pd", "cvtdq2pd", "roundsd", "vminsd", "vmaxsd", "vsqrtsd", "vcvtsd2ss",
    "vcvtsd2si", "vcvttsd2si", "vmovq", "cmpsd", "vcmpsd", "pinsrq", "pextrq", "vpinsrq",
    "vpextrq", "vmovlps", "vmovhps", "vmovlpd", "vmovhpd", nullptr,
};

/* SIMD whose width in memory is neither the register's nor fixed (it depends on the form). */
static const char *const VARIABLE_WIDTH[] = {
    "pinsrb", "pinsrw", "pextrb", "pextrw", "vpinsrb", "vpinsrw", "vpextrb", "vpextrw",
    "vcvtph2ps", "vcvtps2ph", "vinsertf128", "vinserti128", "vextractf128", "vextracti128",
    "vbroadcastf128", "vbroadcasti128", "vpbroadcastb", "vpbroadcastw", "vpbroadcastd",
    "vpbroadcastq", "cvtpd2ps", "cvtpd2dq", "cvttpd2dq", "vcvtpd2ps", "vcvtpd2dq", "vcvttpd2dq",
    "vcvtps2pd", "vcvtdq2pd", "maskmovdqu", "vmaskmovps", "vmaskmovpd", "vpmaskmovd",
    "vpmaskmovq", nullptr,
};
static const char *const VARIABLE_WIDTH_PREFIXES[] = {
    "pmovzx", "pmovsx", "vpmovzx", "vpmovsx", "vgather", "vpgather", nullptr,
};

/* Legacy SSE with a 128-bit operand that does NOT require alignment (the others need 16). */
static const char *const SSE_UNALIGNED[] = {
    "movups", "movupd", "movdqu", "lddqu", "pcmpestri", "pcmpestrm", "pcmpistri", "pcmpistrm",
    nullptr,
};

/* VEX/EVEX: only these require alignment to the vector size. */
static const char *const VEX_ALIGNED[] = {
    "vmovaps", "vmovapd", "vmovdqa", "vmovdqa32", "vmovdqa64", "vmovntps", "vmovntpd",
    "vmovntdq", "vmovntdqa", nullptr,
};

/* Read their memory operand without writing it. */
static const char *const NO_DATA_WRITE[] = {
    "cmp", "test", "bt", "push", "comiss", "comisd", "ucomiss", "ucomisd", "vcomiss",
    "vucomiss", "vcomisd", "vucomisd", "ptest", "vptest", nullptr,
};

static const char *const SHIFTS[] = {
    "shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr", nullptr,
};

static bool starts_with_any(Str text, const char *const *prefixes) {
    for (; *prefixes != nullptr; prefixes++) {
        if (str_starts_with(text, str_from_cstr(*prefixes))) {
            return true;
        }
    }
    return false;
}

/* The first xmm, ymm or zmm register operand, or nullptr. */
static const NasmRegister *vector_register(const NasmOperation *instruction) {
    for (size_t i = 0; i < instruction->operand_count; i++) {
        const NasmOperand *operand = &instruction->operands[i];
        NasmRegisterBank bank = operand->reg.bank;
        if (operand->kind == NASM_OPERAND_REGISTER
            && (bank == NASM_BANK_XMM || bank == NASM_BANK_YMM || bank == NASM_BANK_ZMM)) {
            return &operand->reg;
        }
    }
    return nullptr;
}

int access_width(const NasmOperation *instruction, const NasmOperand *memory) {
    if (memory->size != 0) {
        return memory->size;
    }
    Str m = instruction->word;
    if (mnemonic_in(m, SCALAR_4)) {
        return 4;
    }
    if (mnemonic_in(m, SCALAR_8)) {
        return 8;
    }
    if (mnemonic_in(m, VARIABLE_WIDTH) || starts_with_any(m, VARIABLE_WIDTH_PREFIXES)) {
        return 0;
    }
    bool is_scalar_fma = str_starts_with(m, STR_LIT("vf"))
                         && (str_ends_with(m, STR_LIT("ss")) || str_ends_with(m, STR_LIT("sd")));
    if (is_scalar_fma) {
        return str_ends_with(m, STR_LIT("ss")) ? 4 : 8;
    }
    const NasmRegister *vector = vector_register(instruction);
    if (vector != nullptr) {
        if (str_starts_with(m, STR_LIT("cvtsi2")) || str_starts_with(m, STR_LIT("vcvtsi2"))) {
            return 0;
        }
        return vector->width / 8;   /* a packed operation: the whole vector */
    }
    if (mnemonic_in(m, (const char *const[]){ "push", "pop", nullptr })) {
        return 8;
    }
    if (mnemonic_in(m, (const char *const[]){ "movzx", "movsx", "lea", nullptr })
        || starts_with_any(m, (const char *const[]){ "j", "call", "set", nullptr })) {
        return 0;
    }
    if (str_equal(m, STR_LIT("movsxd"))) {
        return 4;
    }
    for (size_t i = 0; i < instruction->operand_count; i++) {
        const NasmOperand *operand = &instruction->operands[i];
        if (operand->kind != NASM_OPERAND_REGISTER) {
            continue;
        }
        if (operand->reg.bank == NASM_BANK_GPR) {
            /* The count of a shift (cl) says nothing about the width of the data. */
            if (mnemonic_in(m, SHIFTS) && str_equal(nasm_register_name(&operand->reg),
                                                    STR_LIT("cl"))) {
                continue;
            }
            return operand->reg.width / 8;
        }
        if (operand->reg.bank == NASM_BANK_MMX) {
            return 8;
        }
    }
    return 0;
}

bool access_writes_memory(const NasmOperation *instruction, size_t position) {
    Str m = instruction->word;
    if (mnemonic_in(m, (const char *const[]){ "xchg", "xadd", "cmpxchg", nullptr })) {
        return true;
    }
    if (position != 0 || mnemonic_in(m, NO_DATA_WRITE) || str_equal(m, STR_LIT("lea"))) {
        return false;
    }
    if (mnemonic_in(m, (const char *const[]){ "mul", "div", "idiv", nullptr })
        || (str_equal(m, STR_LIT("imul")) && instruction->operand_count == 1)) {
        return false;
    }
    if (starts_with_any(m, (const char *const[]){ "j", "call", "prefetch", nullptr })
        || mnemonic_in(m, (const char *const[]){ "clflush", "clflushopt", "push", nullptr })) {
        return false;
    }
    return true;
}

int access_simd_alignment(const NasmOperation *instruction) {
    const NasmOperand *memory = nullptr;
    for (size_t i = 0; i < instruction->operand_count && memory == nullptr; i++) {
        if (instruction->operands[i].kind == NASM_OPERAND_MEMORY) {
            memory = &instruction->operands[i];
        }
    }
    if (memory == nullptr) {
        return 0;
    }
    Str m = instruction->word;
    const NasmRegister *vector = vector_register(instruction);
    if (mnemonic_in(m, VEX_ALIGNED)) {
        return vector != nullptr ? vector->width / 8 : 16;
    }
    if (str_starts_with(m, STR_LIT("v")) || vector == nullptr || vector->bank != NASM_BANK_XMM
        || mnemonic_in(m, SSE_UNALIGNED)) {
        return 0;
    }
    return access_width(instruction, memory) == 16 ? 16 : 0;
}
