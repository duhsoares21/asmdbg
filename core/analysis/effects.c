/*
 * analysis/effects.c — the lists of instructions by how they use their operands.
 */
#include "analysis/effects.h"

#include <assert.h>

#include "analysis/mnemonics.h"

/* Read their operands, write none of them. */
static const char *const NO_WRITE[] = {
    "cmp", "test", "bt", "comiss", "comisd", "ucomiss", "ucomisd", "ptest", "vptest", "push",
    "jmp", "call", "ret", "nop", "vcomiss", "vcomisd", "vucomiss", "vucomisd", "prefetch",
    "prefetchnta", "prefetcht0", "prefetcht1", "prefetcht2", "clflush", nullptr,
};

/* Write the first operand without reading it. */
static const char *const PURE_WRITE[] = {
    "mov", "movzx", "movsx", "movsxd", "lea", "movss", "movsd", "movaps", "movups", "movapd",
    "movupd", "movd", "movq", "movdqa", "movdqu", "pop", "cvtsi2ss", "cvtsi2sd", "cvtss2sd",
    "cvtsd2ss", "cvttss2si", "cvttsd2si", "cvtss2si", "cvtsd2si", "cvtdq2ps", "cvtps2dq",
    "cvttps2dq", "movbe", "popcnt", "lzcnt", "tzcnt", "bsf", "bsr", "rdtsc", "vmovss", "vmovsd",
    "vmovaps", "vmovups", "vmovd", "vmovq", "vmovdqa", "vmovdqu", "pmovmskb", "movmskps",
    "movmskpd", "pshufd", "sqrtss", "sqrtsd", "rcpss", "rsqrtss", nullptr,
};

/* With the same register twice (xor eax, eax), the result does not depend on the register. */
static const char *const ZERO_IDIOMS[] = {
    "xor", "sub", "pxor", "xorps", "xorpd", "vpxor", "vxorps", "vxorpd", "sbb", nullptr,
};

/* String instructions without operands: they use rsi, rdi, rcx and rax implicitly. */
static const char *const STRING_INSTRUCTIONS[] = {
    "movsb", "movsw", "movsd", "movsq", "stosb", "stosw", "stosd", "stosq", "lodsb", "lodsw",
    "lodsd", "lodsq", "scasb", "scasw", "scasd", "scasq", "cmpsb", "cmpsw", "cmpsq", nullptr,
};

static const char *const SHIFTS[] = {
    "shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr", "shld", "shrd", nullptr,
};

static Effects fixed(RegSet reads, const int *writes, int write_count) {
    Effects effects = { .reads = reads, .write_count = write_count };
    for (int i = 0; i < write_count; i++) {
        effects.writes[i] = writes[i];
    }
    return effects;
}

static void add_write(Effects *effects, int family, const NasmOperand *operand) {
    if (family == REG_NONE) {
        return;
    }
    effects->writes[effects->write_count++] = family;
    if (operand->kind == NASM_OPERAND_REGISTER && operand->reg.bank == NASM_BANK_GPR
        && operand->reg.width < 32) {
        effects->partial |= regset_of(family);
    }
}

int effects_operand_family(const NasmOperand *operand) {
    return operand->kind == NASM_OPERAND_REGISTER ? regset_family(&operand->reg) : REG_NONE;
}

/* The registers of the address of a memory operand: base and index (not rip). */
static RegSet address_registers(const NasmOperand *operand) {
    RegSet registers = 0;
    if (operand->kind != NASM_OPERAND_MEMORY) {
        return registers;
    }
    const NasmRegister *parts[] = { operand->memory.base, operand->memory.index };
    for (int i = 0; i < 2; i++) {
        if (parts[i] != nullptr && parts[i]->bank == NASM_BANK_GPR) {
            registers |= regset_of(regset_family(parts[i]));
        }
    }
    return registers;
}

Effects effects_of(const NasmOperation *instruction) {
    Str m = instruction->word;
    size_t count = instruction->operand_count;
    const NasmOperand *operands = instruction->operands;
    Effects effects = { 0 };
    RegSet operand_registers = 0;   /* every register operand */
    RegSet sources = 0;             /* register operands after the first */
    int families[8];
    assert(count <= 8);
    for (size_t i = 0; i < count; i++) {
        effects.reads |= address_registers(&operands[i]);
        families[i] = effects_operand_family(&operands[i]);
        if (families[i] != REG_NONE) {
            operand_registers |= regset_of(families[i]);
            sources |= i > 0 ? regset_of(families[i]) : 0;
        }
    }
    int destination = count > 0 ? families[0] : REG_NONE;
    RegSet rax = regset_of(REG_RAX);
    RegSet rdx = regset_of(REG_RDX);

    if (mnemonic_in(m, (const char *const[]){ "cdq", "cqo", "cwd", nullptr })) {
        return fixed(rax, (const int[]){ REG_RDX }, 1);
    }
    if (mnemonic_in(m, (const char *const[]){ "cdqe", "cwde", "cbw", nullptr })) {
        return fixed(rax, (const int[]){ REG_RAX }, 1);
    }
    bool is_divide = mnemonic_in(m, (const char *const[]){ "div", "idiv", nullptr });
    if (is_divide || str_equal(m, STR_LIT("mul"))
        || (str_equal(m, STR_LIT("imul")) && count == 1)) {
        RegSet reads = effects.reads | rax | (is_divide ? rdx : 0) | operand_registers;
        return fixed(reads, (const int[]){ REG_RAX, REG_RDX }, 2);
    }
    if (str_equal(m, STR_LIT("syscall"))) {
        RegSet reads = rax | regset_of(REG_RDI) | regset_of(REG_RSI) | rdx | regset_of(REG_R10)
                       | regset_of(REG_R8) | regset_of(REG_R9);
        return fixed(reads, (const int[]){ REG_RAX, REG_RCX, REG_R11 }, 3);
    }
    if (str_equal(m, STR_LIT("cpuid"))) {
        return fixed(rax | regset_of(REG_RCX),
                     (const int[]){ REG_RAX, REG_RBX, REG_RCX, REG_RDX }, 4);
    }
    if (mnemonic_in(m, STRING_INSTRUCTIONS) && count == 0) {
        RegSet reads = regset_of(REG_RSI) | regset_of(REG_RDI) | regset_of(REG_RCX) | rax;
        if (instruction->prefix_count > 0) {
            return fixed(reads, (const int[]){ REG_RSI, REG_RDI, REG_RCX }, 3);
        }
        return fixed(reads, (const int[]){ REG_RSI, REG_RDI }, 2);
    }
    if (str_equal(m, STR_LIT("xchg"))) {
        effects.reads |= operand_registers;
        for (size_t i = 0; i < count; i++) {
            if (families[i] != REG_NONE) {
                effects.writes[effects.write_count++] = families[i];
            }
        }
        return effects;
    }
    if (mnemonic_in(m, SHIFTS) && regset_has(sources, REG_RCX)) {
        effects.reads |= regset_of(REG_RCX);
    }
    if (mnemonic_in(m, NO_WRITE)) {
        effects.reads |= operand_registers;
        return effects;
    }
    if (str_starts_with(m, STR_LIT("set"))) {
        if (count > 0) {
            add_write(&effects, destination, &operands[0]);
        }
        return effects;
    }
    if (str_starts_with(m, STR_LIT("cmov"))) {
        effects.reads |= operand_registers;
        add_write(&effects, destination, &operands[0]);
        return effects;
    }
    bool is_zero_idiom = mnemonic_in(m, ZERO_IDIOMS) && count == 2 && destination != REG_NONE
                         && destination == families[1];
    if (is_zero_idiom && operands[0].kind == NASM_OPERAND_REGISTER
        && operands[1].kind == NASM_OPERAND_REGISTER
        && str_equal(nasm_register_name(&operands[0].reg), nasm_register_name(&operands[1].reg))) {
        add_write(&effects, destination, &operands[0]);
        return effects;
    }
    bool is_pure_write = mnemonic_in(m, PURE_WRITE)
                         || (str_equal(m, STR_LIT("imul")) && count == 3)
                         || (str_starts_with(m, STR_LIT("v")) && count == 3);
    if (is_pure_write) {
        effects.reads |= sources;
        if (str_starts_with(m, STR_LIT("cvtsi2")) && destination != REG_NONE) {
            effects.partial |= regset_of(destination);
        }
        if (count > 0) {
            add_write(&effects, destination, &operands[0]);
        }
        return effects;
    }
    /* Anything else reads every register operand and writes the first. */
    effects.reads |= operand_registers;
    if (count > 0) {
        add_write(&effects, destination, &operands[0]);
    }
    return effects;
}
