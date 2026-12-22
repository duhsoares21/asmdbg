/*
 * dos/cpu.c — executes one 8086/80186/386 real-mode instruction at a time.
 *
 * dos_cpu_step reads the prefixes, then hands the opcode to `execute`, a switch over the
 * one-byte opcodes; 0Fh leads to `execute_0f`, the two-byte map of the 386. Ranges of opcodes
 * that share one rule (the eight arithmetic operations, INC/DEC/PUSH/POP of each register,
 * the sixteen conditions of Jcc) are dispatched before the switch.
 *
 * Operand size is a number of bytes: 1, 2 or 4. Instructions that work on words take the
 * size from word_size(), which is 4 when the 66h prefix is present. That is how one function
 * runs both the 8086 form of an instruction and its 386 form.
 *
 * Every function that can fault returns bool, and a false travels straight up to
 * dos_cpu_step. A fault is detected before the instruction writes anything wherever the 386
 * does the same (decoding, a bad encoding). The exceptions are the ones the 386 also has: a
 * string instruction that faults halfway keeps the elements already moved, and a far return
 * whose 32-bit offset is out of range has already popped its operands.
 */
#include "dos/cpu.h"

#include <stdarg.h>
#include <stdio.h>

#include "dos/alu.h"

/* ------------------------------------------------------------------ faults */

[[gnu::format(gnu_printf, 3, 4)]] [[nodiscard]]
static bool raise_fault(DosCpu *cpu, DosFaultKind kind, const char *format, ...) {
    cpu->fault.kind = kind;
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(cpu->fault.message, sizeof cpu->fault.message, format, arguments);
    va_end(arguments);
    return false;
}

const char *dos_cpu_fault_kind_name(DosFaultKind kind) {
    switch (kind) {
    case DOS_FAULT_INVALID: return "invalid";
    case DOS_FAULT_UNSUPPORTED: return "unsupported";
    case DOS_FAULT_GP: return "gp";
    }
    return "invalid";
}

/* ------------------------------------------------------------------ memory and stack */

static uint8_t read_linear(DosCpu *cpu, uint32_t linear) {
    if (cpu->bus.before_read != nullptr) {
        cpu->bus.before_read(cpu->bus.context, linear);
    }
    return cpu->memory[linear];
}

static void write_linear(DosCpu *cpu, uint32_t linear, uint8_t value) {
    if (cpu->bus.before_write != nullptr) {
        cpu->bus.before_write(cpu->bus.context, linear);
    }
    cpu->memory[linear] = value;
}

uint8_t dos_cpu_read8(DosCpu *cpu, uint16_t segment, uint32_t offset) {
    return read_linear(cpu, dos_cpu_linear(segment, offset));
}

uint16_t dos_cpu_read16(DosCpu *cpu, uint16_t segment, uint32_t offset) {
    uint8_t low = read_linear(cpu, dos_cpu_linear(segment, offset));
    uint8_t high = read_linear(cpu, dos_cpu_linear(segment, offset + 1));
    return (uint16_t)(low | high << 8);
}

uint32_t dos_cpu_read32(DosCpu *cpu, uint16_t segment, uint32_t offset) {
    uint32_t low = dos_cpu_read16(cpu, segment, offset);
    uint32_t high = dos_cpu_read16(cpu, segment, offset + 2);
    return low | high << 16;
}

void dos_cpu_write8(DosCpu *cpu, uint16_t segment, uint32_t offset, uint8_t value) {
    write_linear(cpu, dos_cpu_linear(segment, offset), value);
}

void dos_cpu_write16(DosCpu *cpu, uint16_t segment, uint32_t offset, uint16_t value) {
    write_linear(cpu, dos_cpu_linear(segment, offset), (uint8_t)value);
    write_linear(cpu, dos_cpu_linear(segment, offset + 1), (uint8_t)(value >> 8));
}

void dos_cpu_write32(DosCpu *cpu, uint16_t segment, uint32_t offset, uint32_t value) {
    dos_cpu_write16(cpu, segment, offset, (uint16_t)value);
    dos_cpu_write16(cpu, segment, offset + 2, (uint16_t)(value >> 16));
}

static uint32_t read_memory(DosCpu *cpu, uint16_t segment, uint32_t offset, int size) {
    switch (size) {
    case 1: return dos_cpu_read8(cpu, segment, offset);
    case 2: return dos_cpu_read16(cpu, segment, offset);
    default: return dos_cpu_read32(cpu, segment, offset);
    }
}

static void write_memory(DosCpu *cpu, uint16_t segment, uint32_t offset, int size,
                         uint32_t value) {
    switch (size) {
    case 1: dos_cpu_write8(cpu, segment, offset, (uint8_t)value); break;
    case 2: dos_cpu_write16(cpu, segment, offset, (uint16_t)value); break;
    default: dos_cpu_write32(cpu, segment, offset, value); break;
    }
}

/* In real mode only SP moves, even when a 32-bit value is pushed: the high half of ESP stays. */
static void push(DosCpu *cpu, int size, uint32_t value) {
    uint16_t sp = (uint16_t)(dos_cpu_reg16(cpu, DOS_SP) - size);
    dos_cpu_set_reg16(cpu, DOS_SP, sp);
    write_memory(cpu, cpu->segments[DOS_SS], sp, size, value);
}

static uint32_t pop(DosCpu *cpu, int size) {
    uint16_t sp = dos_cpu_reg16(cpu, DOS_SP);
    uint32_t value = read_memory(cpu, cpu->segments[DOS_SS], sp, size);
    dos_cpu_set_reg16(cpu, DOS_SP, (uint16_t)(sp + size));
    return value;
}

void dos_cpu_push16(DosCpu *cpu, uint16_t value) {
    push(cpu, 2, value);
}

uint16_t dos_cpu_pop16(DosCpu *cpu) {
    return (uint16_t)pop(cpu, 2);
}

/* ------------------------------------------------------------------ instruction bytes */

static uint8_t fetch8(DosCpu *cpu) {
    uint8_t byte = cpu->memory[dos_cpu_linear(cpu->segments[DOS_CS], cpu->ip)];
    cpu->ip += 1;
    cpu->fetched += 1;
    return byte;
}

static uint16_t fetch16(DosCpu *cpu) {
    uint8_t low = fetch8(cpu);
    return (uint16_t)(low | fetch8(cpu) << 8);
}

static uint32_t fetch32(DosCpu *cpu) {
    uint32_t low = fetch16(cpu);
    return low | (uint32_t)fetch16(cpu) << 16;
}

static int8_t fetch_signed8(DosCpu *cpu) {
    return (int8_t)fetch8(cpu);
}

static uint32_t fetch_immediate(DosCpu *cpu, int size) {
    switch (size) {
    case 1: return fetch8(cpu);
    case 2: return fetch16(cpu);
    default: return fetch32(cpu);
    }
}

/* ------------------------------------------------------------------ registers and sizes */

static int word_size(const DosCpu *cpu) {
    return cpu->operand_32 ? 4 : 2;
}

static int64_t sign_extend(uint64_t value, int size) {
    if (size == 8) {
        return (int64_t)value;
    }
    uint64_t sign = (uint64_t)1 << (size * 8 - 1);
    value &= (sign << 1) - 1;
    return (int64_t)(value ^ sign) - (int64_t)sign;
}

static uint32_t get_register(const DosCpu *cpu, int index, int size) {
    switch (size) {
    case 1: return dos_cpu_reg8(cpu, index);
    case 2: return dos_cpu_reg16(cpu, (DosRegister)index);
    default: return cpu->regs[index];
    }
}

static void set_register(DosCpu *cpu, int index, int size, uint32_t value) {
    switch (size) {
    case 1: dos_cpu_set_reg8(cpu, index, (uint8_t)value); break;
    case 2: dos_cpu_set_reg16(cpu, (DosRegister)index, (uint16_t)value); break;
    default: cpu->regs[index] = value; break;
    }
}

static uint16_t data_segment(const DosCpu *cpu) {
    return cpu->segments[cpu->segment_override >= 0 ? cpu->segment_override : DOS_DS];
}

static void set_flag(DosCpu *cpu, uint16_t flag, bool is_set) {
    cpu->flags = is_set ? (cpu->flags | flag) : (cpu->flags & ~flag);
}

/* Near jumps. A 16-bit target wraps within the segment; a 32-bit EIP beyond FFFFh is a
   general protection fault in real mode. */
[[nodiscard]] static bool set_ip(DosCpu *cpu, uint32_t value, int size) {
    if (size == 4 && value > 0xFFFF) {
        return raise_fault(cpu, DOS_FAULT_GP,
                           "EIP %08Xh passa do limite de 64 KiB do segmento de codigo no modo "
                           "real (#GP)", value);
    }
    cpu->ip = (uint16_t)value;
    return true;
}

/* ------------------------------------------------------------------ ModR/M */

/* 8086 addressing: mod and r/m pick one of eight base/index sums. BP-based forms use SS. */
static void decode_address16(DosCpu *cpu, uint8_t mod, uint8_t rm) {
    DosSegment segment = DOS_DS;
    uint32_t offset;
    if (mod == 0 && rm == 6) {
        offset = fetch16(cpu);
    } else {
        uint16_t bx = dos_cpu_reg16(cpu, DOS_BX);
        uint16_t bp = dos_cpu_reg16(cpu, DOS_BP);
        uint16_t si = dos_cpu_reg16(cpu, DOS_SI);
        uint16_t di = dos_cpu_reg16(cpu, DOS_DI);
        switch (rm) {
        case 0: offset = bx + si; break;
        case 1: offset = bx + di; break;
        case 2: offset = bp + si; segment = DOS_SS; break;
        case 3: offset = bp + di; segment = DOS_SS; break;
        case 4: offset = si; break;
        case 5: offset = di; break;
        case 6: offset = bp; segment = DOS_SS; break;
        default: offset = bx; break;
        }
        if (mod == 1) {
            offset += (uint32_t)fetch_signed8(cpu);
        } else if (mod == 2) {
            offset += fetch16(cpu);
        }
    }
    cpu->ea_offset = offset & 0xFFFF;
    cpu->ea_segment = cpu->segments[cpu->segment_override >= 0 ? cpu->segment_override : segment];
}

/* 386 addressing (67h prefix): base + index * scale + displacement, with a SIB byte when
   r/m is 4. An offset beyond 64 KiB is #GP in real mode, except for LEA, which only
   computes it. */
[[nodiscard]] static bool decode_address32(DosCpu *cpu, uint8_t mod, uint8_t rm) {
    DosSegment segment = DOS_DS;
    uint32_t offset;
    if (rm == 4) {
        uint8_t sib = fetch8(cpu);
        uint8_t scale = sib >> 6;
        uint8_t index = (sib >> 3) & 7;
        uint8_t base = sib & 7;
        if (base == DOS_BP && mod == 0) {
            offset = fetch32(cpu);
        } else {
            offset = cpu->regs[base];
            if (base == DOS_SP || base == DOS_BP) {
                segment = DOS_SS;
            }
        }
        if (index != DOS_SP) {
            offset += cpu->regs[index] << scale;
        }
    } else if (rm == 5 && mod == 0) {
        offset = fetch32(cpu);
    } else {
        offset = cpu->regs[rm];
        if (rm == DOS_BP) {
            segment = DOS_SS;
        }
    }
    if (mod == 1) {
        offset += (uint32_t)fetch_signed8(cpu);
    } else if (mod == 2) {
        offset += fetch32(cpu);
    }

    if (offset > 0xFFFF && cpu->last_opcode != 0x8D) {
        return raise_fault(cpu, DOS_FAULT_GP,
                           "endereco %08Xh passa do limite de 64 KiB do segmento no modo real "
                           "(excecao 13, #GP): no modo real o offset de 32 bits tem de ficar "
                           "abaixo de 10000h", offset);
    }
    cpu->ea_offset = offset;
    cpu->ea_segment = cpu->segments[cpu->segment_override >= 0 ? cpu->segment_override : segment];
    return true;
}

/* Reads the ModR/M byte and whatever addressing bytes follow it, and records where the r/m
   operand is (a register, or ea_segment:ea_offset). The reg field goes to *reg_field. */
[[nodiscard]] static bool decode_modrm(DosCpu *cpu, int *reg_field) {
    uint8_t modrm = fetch8(cpu);
    uint8_t mod = modrm >> 6;
    uint8_t rm = modrm & 7;
    *reg_field = (modrm >> 3) & 7;

    cpu->operand_is_register = mod == 3;
    if (mod == 3) {
        cpu->ea_register = rm;
        return true;
    }
    if (cpu->address_32) {
        return decode_address32(cpu, mod, rm);
    }
    decode_address16(cpu, mod, rm);
    return true;
}

static uint32_t read_rm(DosCpu *cpu, int size) {
    if (cpu->operand_is_register) {
        return get_register(cpu, cpu->ea_register, size);
    }
    return read_memory(cpu, cpu->ea_segment, cpu->ea_offset, size);
}

static void write_rm(DosCpu *cpu, int size, uint32_t value) {
    if (cpu->operand_is_register) {
        set_register(cpu, cpu->ea_register, size, value);
    } else {
        write_memory(cpu, cpu->ea_segment, cpu->ea_offset, size, value);
    }
}

/* LEA, LDS, far CALL/JMP through memory and BOUND have no register form. */
[[nodiscard]] static bool require_memory_operand(DosCpu *cpu, const char *instruction) {
    if (cpu->operand_is_register) {
        return raise_fault(cpu, DOS_FAULT_INVALID,
                           "%s exige um operando de memoria (codificacao invalida)", instruction);
    }
    return true;
}

/* ------------------------------------------------------------------ interrupts */

void dos_cpu_init(DosCpu *cpu, uint8_t *memory, DosBus bus) {
    *cpu = (DosCpu){
        .memory = memory,
        .bus = bus,
        .flags = 0x0202,
        .segment_override = -1,
    };
}

bool dos_cpu_interrupt(DosCpu *cpu, uint8_t number) {
    switch (cpu->bus.interrupt(cpu->bus.context, number)) {
    case DOS_INTERRUPT_HANDLED:
        return true;
    case DOS_INTERRUPT_STOP:
        cpu->stopped_by_bus = true;
        return false;
    case DOS_INTERRUPT_DELIVER:
        break;
    }
    push(cpu, 2, cpu->flags);
    push(cpu, 2, cpu->segments[DOS_CS]);
    push(cpu, 2, cpu->ip);
    cpu->flags &= ~(DOS_FLAG_IF | DOS_FLAG_TF);
    cpu->ip = dos_cpu_read16(cpu, 0, number * 4u);
    cpu->segments[DOS_CS] = dos_cpu_read16(cpu, 0, number * 4u + 2);
    return true;
}

/* Divide error and BOUND: since the 286 the interrupt returns to the faulting instruction
   itself, which is also what lets the debugger show the right line. */
[[nodiscard]] static bool interrupt_at_instruction(DosCpu *cpu, uint8_t number) {
    cpu->segments[DOS_CS] = cpu->start_cs;
    cpu->ip = cpu->start_ip;
    return dos_cpu_interrupt(cpu, number);
}

/* ------------------------------------------------------------------ multiply and divide */

/* MUL and IMUL with one operand: AL, AX or EAX times `value`, into AX, DX:AX or EDX:EAX.
   CF and OF say whether the high half is needed. */
static void multiply(DosCpu *cpu, uint32_t value, int size, bool is_signed) {
    uint32_t accumulator = get_register(cpu, DOS_AX, size);
    uint32_t mask = dos_alu_size_mask(size);
    uint64_t product;
    bool needs_high_half;
    if (is_signed) {
        int64_t signed_product = sign_extend(accumulator, size) * sign_extend(value, size);
        product = (uint64_t)signed_product;
        needs_high_half = signed_product != sign_extend(product & mask, size);
    } else {
        product = (uint64_t)accumulator * value;
        needs_high_half = (product >> (size * 8)) != 0;
    }

    if (size == 1) {
        dos_cpu_set_reg16(cpu, DOS_AX, (uint16_t)product);
    } else {
        set_register(cpu, DOS_AX, size, (uint32_t)product);
        set_register(cpu, DOS_DX, size, (uint32_t)(product >> (size * 8)));
    }
    set_flag(cpu, DOS_FLAG_CF | DOS_FLAG_OF, needs_high_half);
}

/* The absolute value, in a type wide enough for INT64_MIN. */
static uint64_t magnitude(int64_t value) {
    return value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
}

/* DIV and IDIV: AX, DX:AX or EDX:EAX divided by `value`. Division by zero, or a quotient
   that does not fit, raises interrupt 0. IDIV truncates towards zero and the remainder takes
   the sign of the dividend. */
[[nodiscard]] static bool divide(DosCpu *cpu, uint32_t value, int size, bool is_signed) {
    if (value == 0) {
        return interrupt_at_instruction(cpu, 0);
    }

    uint64_t dividend;
    if (size == 1) {
        dividend = dos_cpu_reg16(cpu, DOS_AX);
    } else {
        dividend = (uint64_t)get_register(cpu, DOS_DX, size) << (size * 8)
                   | get_register(cpu, DOS_AX, size);
    }

    uint64_t quotient;
    uint64_t remainder;
    if (is_signed) {
        int64_t numerator = sign_extend(dividend, size * 2);
        int64_t divisor = sign_extend(value, size);
        uint64_t numerator_magnitude = magnitude(numerator);
        uint64_t divisor_magnitude = magnitude(divisor);
        uint64_t quotient_magnitude = numerator_magnitude / divisor_magnitude;
        uint64_t remainder_magnitude = numerator_magnitude % divisor_magnitude;
        bool is_negative = (numerator < 0) != (divisor < 0);
        uint64_t largest = (uint64_t)1 << (size * 8 - 1);   /* 80h, 8000h, 80000000h */
        if (quotient_magnitude > (is_negative ? largest : largest - 1)) {
            return interrupt_at_instruction(cpu, 0);
        }
        quotient = is_negative ? 0 - quotient_magnitude : quotient_magnitude;
        remainder = numerator < 0 ? 0 - remainder_magnitude : remainder_magnitude;
    } else {
        quotient = dividend / value;
        remainder = dividend % value;
        if (quotient > dos_alu_size_mask(size)) {
            return interrupt_at_instruction(cpu, 0);
        }
    }

    if (size == 1) {
        dos_cpu_set_reg16(cpu, DOS_AX, (uint16_t)((remainder & 0xFF) << 8 | (quotient & 0xFF)));
    } else {
        set_register(cpu, DOS_AX, size, (uint32_t)quotient);
        set_register(cpu, DOS_DX, size, (uint32_t)remainder);
    }
    return true;
}

/* IMUL with two or three operands keeps only the low half; CF and OF say it lost bits. */
static void store_truncated_product(DosCpu *cpu, int reg, int64_t product, int size) {
    uint32_t low = (uint32_t)product & dos_alu_size_mask(size);
    set_register(cpu, reg, size, low);
    set_flag(cpu, DOS_FLAG_CF | DOS_FLAG_OF, product != sign_extend(low, size));
}

/* ------------------------------------------------------------------ BCD adjustments */

static void decimal_adjust(DosCpu *cpu, bool is_subtraction) {
    int al = dos_cpu_reg8(cpu, 0);
    int old_al = al;
    bool old_carry = cpu->flags & DOS_FLAG_CF;
    uint16_t flags = cpu->flags & ~(DOS_FLAG_CF | DOS_FLAG_AF);
    if ((al & 0x0F) > 9 || (cpu->flags & DOS_FLAG_AF)) {
        al += is_subtraction ? -6 : 6;
        flags |= DOS_FLAG_AF;
        if (old_carry || al > 0xFF || al < 0) {
            flags |= DOS_FLAG_CF;
        }
    }
    if (old_al > 0x99 || old_carry) {
        al += is_subtraction ? -0x60 : 0x60;
        flags |= DOS_FLAG_CF;
    } else if (!is_subtraction) {
        flags &= ~DOS_FLAG_CF;
    }
    cpu->flags = flags;
    dos_cpu_set_reg8(cpu, 0, (uint8_t)al);
    dos_alu_set_sign_zero_parity((uint8_t)al, 1, &cpu->flags);
}

static void ascii_adjust(DosCpu *cpu, bool is_subtraction) {
    uint16_t ax = dos_cpu_reg16(cpu, DOS_AX);
    uint8_t al = (uint8_t)ax;
    uint8_t ah = (uint8_t)(ax >> 8);
    if ((ax & 0x0F) > 9 || (cpu->flags & DOS_FLAG_AF)) {
        al = (uint8_t)(al + (is_subtraction ? -6 : 6));
        ah = (uint8_t)(ah + (is_subtraction ? -1 : 1));
        cpu->flags |= DOS_FLAG_AF | DOS_FLAG_CF;
    } else {
        cpu->flags &= ~(DOS_FLAG_AF | DOS_FLAG_CF);
    }
    dos_cpu_set_reg16(cpu, DOS_AX, (uint16_t)(ah << 8 | (al & 0x0F)));
}

/* ------------------------------------------------------------------ string instructions */

[[nodiscard]] static bool check_string_offset(DosCpu *cpu, uint32_t offset) {
    if (offset > 0xFFFF) {
        return raise_fault(cpu, DOS_FAULT_GP,
                           "ESI/EDI = %08Xh passa do limite de 64 KiB do segmento no modo real "
                           "(#GP)", offset);
    }
    return true;
}

[[nodiscard]] static bool read_string_element(DosCpu *cpu, uint16_t segment, uint32_t offset,
                                              int size, uint32_t *value) {
    if (!check_string_offset(cpu, offset)) {
        return false;
    }
    *value = read_memory(cpu, segment, offset, size);
    return true;
}

[[nodiscard]] static bool write_string_element(DosCpu *cpu, uint32_t offset, int size,
                                               uint32_t value) {
    if (!check_string_offset(cpu, offset)) {
        return false;
    }
    write_memory(cpu, cpu->segments[DOS_ES], offset, size, value);
    return true;
}

/* A 32-bit port access is two word accesses, at the port and the one two above it. */
static uint32_t port_in(DosCpu *cpu, uint16_t port, int size) {
    uint32_t value = cpu->bus.port_in(cpu->bus.context, port, size != 1);
    if (size == 4) {
        value |= (uint32_t)cpu->bus.port_in(cpu->bus.context, (uint16_t)(port + 2), true) << 16;
    }
    return value;
}

static void port_out(DosCpu *cpu, uint16_t port, int size, uint32_t value) {
    cpu->bus.port_out(cpu->bus.context, port, (uint16_t)value, size != 1);
    if (size == 4) {
        cpu->bus.port_out(cpu->bus.context, (uint16_t)(port + 2), (uint16_t)(value >> 16), true);
    }
}

/* One element of MOVS, STOS, LODS, CMPS, SCAS, INS or OUTS. The source is DS:SI (or the
   override), the destination always ES:DI. */
[[nodiscard]] static bool string_element(DosCpu *cpu, uint8_t kind, int size, int index_size,
                                         uint32_t delta) {
    uint16_t source_segment = data_segment(cpu);
    uint32_t si = get_register(cpu, DOS_SI, index_size);
    uint32_t di = get_register(cpu, DOS_DI, index_size);
    uint32_t source;
    uint32_t destination;
    bool moves_si = false;
    bool moves_di = false;

    switch (kind) {
    case 0xA4:      /* MOVS */
        if (!read_string_element(cpu, source_segment, si, size, &source)
            || !write_string_element(cpu, di, size, source)) {
            return false;
        }
        moves_si = moves_di = true;
        break;
    case 0xAA:      /* STOS */
        if (!write_string_element(cpu, di, size, get_register(cpu, DOS_AX, size))) {
            return false;
        }
        moves_di = true;
        break;
    case 0xAC:      /* LODS */
        if (!read_string_element(cpu, source_segment, si, size, &source)) {
            return false;
        }
        set_register(cpu, DOS_AX, size, source);
        moves_si = true;
        break;
    case 0xA6:      /* CMPS */
        if (!read_string_element(cpu, source_segment, si, size, &source)
            || !read_string_element(cpu, cpu->segments[DOS_ES], di, size, &destination)) {
            return false;
        }
        dos_alu_arithmetic(DOS_ALU_CMP, source, destination, size, &cpu->flags);
        moves_si = moves_di = true;
        break;
    case 0xAE:      /* SCAS */
        if (!read_string_element(cpu, cpu->segments[DOS_ES], di, size, &destination)) {
            return false;
        }
        dos_alu_arithmetic(DOS_ALU_CMP, get_register(cpu, DOS_AX, size), destination, size,
                           &cpu->flags);
        moves_di = true;
        break;
    case 0x6C:      /* INS: the port is read even if the store then faults, as on the 386 */
        source = port_in(cpu, dos_cpu_reg16(cpu, DOS_DX), size);
        if (!write_string_element(cpu, di, size, source)) {
            return false;
        }
        moves_di = true;
        break;
    default:        /* 6Eh, OUTS */
        if (!read_string_element(cpu, source_segment, si, size, &source)) {
            return false;
        }
        port_out(cpu, dos_cpu_reg16(cpu, DOS_DX), size, source);
        moves_si = true;
        break;
    }

    if (moves_si) {
        set_register(cpu, DOS_SI, index_size, si + delta);
    }
    if (moves_di) {
        set_register(cpu, DOS_DI, index_size, di + delta);
    }
    return true;
}

/* With REP the element repeats while CX (ECX with 67h) is not zero; REPE/REPNE also stop
   CMPS and SCAS on the first mismatch or match. A count of zero does nothing at all. */
[[nodiscard]] static bool string_instruction(DosCpu *cpu, uint8_t opcode) {
    int size = (opcode & 1) == 0 ? 1 : word_size(cpu);
    int index_size = cpu->address_32 ? 4 : 2;
    uint32_t delta = (cpu->flags & DOS_FLAG_DF) ? (uint32_t)-size : (uint32_t)size;
    uint8_t kind = opcode & 0xFE;
    uint8_t repeat = cpu->repeat_prefix;

    if (repeat != 0 && get_register(cpu, DOS_CX, index_size) == 0) {
        return true;
    }
    for (;;) {
        if (!string_element(cpu, kind, size, index_size, delta)) {
            return false;
        }
        if (repeat == 0) {
            return true;
        }
        uint32_t count = (get_register(cpu, DOS_CX, index_size) - 1)
                         & dos_alu_size_mask(index_size);
        set_register(cpu, DOS_CX, index_size, count);
        if (count == 0) {
            return true;
        }
        if (kind == 0xA6 || kind == 0xAE) {
            bool zero = cpu->flags & DOS_FLAG_ZF;
            if ((repeat == 0xF3 && !zero) || (repeat == 0xF2 && zero)) {
                return true;
            }
        }
    }
}

/* ------------------------------------------------------------------ instruction groups */

/* 00h-3Dh: ADD, OR, ADC, SBB, AND, SUB, XOR, CMP. The low three bits of the opcode say where
   the operands are: r/m,reg / reg,r/m / accumulator,immediate, in bytes or words. */
[[nodiscard]] static bool arithmetic_instruction(DosCpu *cpu, uint8_t opcode) {
    DosAluOperation operation = (DosAluOperation)(opcode >> 3);
    int size = (opcode & 1) ? word_size(cpu) : 1;
    bool stores = operation != DOS_ALU_CMP;

    if ((opcode & 7) >= 4) {
        uint32_t immediate = fetch_immediate(cpu, size);
        uint32_t result = dos_alu_arithmetic(operation, get_register(cpu, DOS_AX, size),
                                             immediate, size, &cpu->flags);
        if (stores) {
            set_register(cpu, DOS_AX, size, result);
        }
        return true;
    }

    int reg;
    if (!decode_modrm(cpu, &reg)) {
        return false;
    }
    uint32_t rm_value = read_rm(cpu, size);
    uint32_t reg_value = get_register(cpu, reg, size);
    if (opcode & 2) {
        uint32_t result = dos_alu_arithmetic(operation, reg_value, rm_value, size, &cpu->flags);
        if (stores) {
            set_register(cpu, reg, size, result);
        }
    } else {
        uint32_t result = dos_alu_arithmetic(operation, rm_value, reg_value, size, &cpu->flags);
        if (stores) {
            write_rm(cpu, size, result);
        }
    }
    return true;
}

/* 80h-83h: arithmetic of r/m with an immediate. 83h sign-extends a byte to the word size. */
[[nodiscard]] static bool arithmetic_immediate(DosCpu *cpu, uint8_t opcode) {
    int size = (opcode & 1) ? word_size(cpu) : 1;
    int reg;
    if (!decode_modrm(cpu, &reg)) {
        return false;
    }
    DosAluOperation operation = (DosAluOperation)reg;
    uint32_t value = read_rm(cpu, size);
    uint32_t immediate;
    if (opcode == 0x83) {
        immediate = (uint32_t)fetch_signed8(cpu) & dos_alu_size_mask(size);
    } else {
        immediate = fetch_immediate(cpu, size);
    }
    uint32_t result = dos_alu_arithmetic(operation, value, immediate, size, &cpu->flags);
    if (operation != DOS_ALU_CMP) {
        write_rm(cpu, size, result);
    }
    return true;
}

/* C0h, C1h, D0h-D3h: shifts and rotates by an immediate, by 1 or by CL. */
[[nodiscard]] static bool shift_instruction(DosCpu *cpu, uint8_t opcode) {
    int size = (opcode & 1) ? word_size(cpu) : 1;
    int reg;
    if (!decode_modrm(cpu, &reg)) {
        return false;
    }
    uint8_t count;
    if (opcode == 0xC0 || opcode == 0xC1) {
        count = fetch8(cpu);
    } else if (opcode == 0xD0 || opcode == 0xD1) {
        count = 1;
    } else {
        count = dos_cpu_reg8(cpu, 1);
    }
    uint32_t value = read_rm(cpu, size);
    write_rm(cpu, size, dos_alu_shift((DosShiftOperation)reg, value, count, size, &cpu->flags));
    return true;
}

/* F6h, F7h: TEST with an immediate, NOT, NEG, MUL, IMUL, DIV, IDIV. */
[[nodiscard]] static bool unary_group(DosCpu *cpu, uint8_t opcode) {
    int size = (opcode & 1) ? word_size(cpu) : 1;
    int reg;
    if (!decode_modrm(cpu, &reg)) {
        return false;
    }
    uint32_t value = read_rm(cpu, size);
    switch (reg) {
    case 0:
    case 1:
        dos_alu_arithmetic(DOS_ALU_AND, value, fetch_immediate(cpu, size), size, &cpu->flags);
        return true;
    case 2:
        write_rm(cpu, size, ~value);
        return true;
    case 3:
        write_rm(cpu, size, dos_alu_arithmetic(DOS_ALU_SUB, 0, value, size, &cpu->flags));
        return true;
    case 4:
    case 5:
        multiply(cpu, value, size, reg == 5);
        return true;
    default:
        return divide(cpu, value, size, reg == 7);
    }
}

/* FEh: INC and DEC of a byte. */
[[nodiscard]] static bool byte_increment_group(DosCpu *cpu) {
    int reg;
    if (!decode_modrm(cpu, &reg)) {
        return false;
    }
    if (reg > 1) {
        return raise_fault(cpu, DOS_FAULT_INVALID, "codificacao invalida FEh /%d", reg);
    }
    write_rm(cpu, 1, dos_alu_increment(read_rm(cpu, 1), reg == 1, 1, &cpu->flags));
    return true;
}

/* LES, LDS, LSS, LFS, LGS: an offset and then a segment, read from memory. */
[[nodiscard]] static bool load_far_pointer(DosCpu *cpu, DosSegment segment,
                                           const char *instruction) {
    int size = word_size(cpu);
    int reg;
    if (!decode_modrm(cpu, &reg) || !require_memory_operand(cpu, instruction)) {
        return false;
    }
    uint32_t offset = read_memory(cpu, cpu->ea_segment, cpu->ea_offset, size);
    uint16_t segment_value = dos_cpu_read16(cpu, cpu->ea_segment, cpu->ea_offset + size);
    set_register(cpu, reg, size, offset);
    cpu->segments[segment] = segment_value;
    if (segment >= DOS_FS) {
        cpu->used_32bit = true;
    }
    return true;
}

/* FFh: INC, DEC, near and far CALL and JMP through r/m, PUSH r/m. */
[[nodiscard]] static bool word_group(DosCpu *cpu) {
    int size = word_size(cpu);
    int reg;
    if (!decode_modrm(cpu, &reg)) {
        return false;
    }
    switch (reg) {
    case 0:
    case 1:
        write_rm(cpu, size, dos_alu_increment(read_rm(cpu, size), reg == 1, size, &cpu->flags));
        return true;
    case 2: {
        uint32_t target = read_rm(cpu, size);
        push(cpu, size, cpu->ip);
        return set_ip(cpu, target, size);
    }
    case 3:
    case 5: {
        if (!require_memory_operand(cpu, reg == 3 ? "call far" : "jmp far")) {
            return false;
        }
        uint32_t offset = read_memory(cpu, cpu->ea_segment, cpu->ea_offset, size);
        uint16_t segment = dos_cpu_read16(cpu, cpu->ea_segment, cpu->ea_offset + size);
        if (reg == 3) {
            push(cpu, size, cpu->segments[DOS_CS]);
            push(cpu, size, cpu->ip);
        }
        cpu->segments[DOS_CS] = segment;
        return set_ip(cpu, offset, size);
    }
    case 4:
        return set_ip(cpu, read_rm(cpu, size), size);
    case 6:
        push(cpu, size, read_rm(cpu, size));
        return true;
    default:
        return raise_fault(cpu, DOS_FAULT_INVALID, "codificacao invalida FFh /7");
    }
}

/* MOV r/m, Sreg (8Ch) and MOV Sreg, r/m (8Eh). */
[[nodiscard]] static bool move_segment(DosCpu *cpu, uint8_t opcode) {
    int reg;
    if (!decode_modrm(cpu, &reg)) {
        return false;
    }
    if (reg > DOS_GS) {
        return raise_fault(cpu, DOS_FAULT_INVALID,
                           "registrador de segmento %d nao existe (%02Xh /%d)", reg, opcode, reg);
    }
    if (reg >= DOS_FS) {
        cpu->used_32bit = true;
    }
    if (opcode == 0x8C) {
        if (cpu->operand_32 && cpu->operand_is_register) {
            cpu->regs[cpu->ea_register] = cpu->segments[reg];   /* MOV r32, Sreg zero-extends */
        } else {
            write_rm(cpu, 2, cpu->segments[reg]);
        }
        return true;
    }
    if (reg == DOS_CS) {
        return raise_fault(cpu, DOS_FAULT_INVALID,
                           "mov cs, ... e invalido (use jmp far para trocar o CS)");
    }
    cpu->segments[reg] = (uint16_t)read_rm(cpu, 2);
    return true;
}

/* A0h-A3h: MOV between the accumulator and a memory offset written in the instruction. */
[[nodiscard]] static bool move_offset(DosCpu *cpu, uint8_t opcode) {
    uint32_t offset = cpu->address_32 ? fetch32(cpu) : fetch16(cpu);
    if (offset > 0xFFFF) {
        return raise_fault(cpu, DOS_FAULT_GP,
                           "endereco %08Xh passa do limite de 64 KiB do segmento no modo real "
                           "(#GP)", offset);
    }
    int size = (opcode & 1) ? word_size(cpu) : 1;
    if (opcode <= 0xA1) {
        set_register(cpu, DOS_AX, size, read_memory(cpu, data_segment(cpu), offset, size));
    } else {
        write_memory(cpu, data_segment(cpu), offset, size, get_register(cpu, DOS_AX, size));
    }
    return true;
}

/* C8h: ENTER makes a stack frame of `frame_size` bytes, copying `level - 1` frame pointers
   of the enclosing procedures (for nested languages like Pascal). */
static void enter(DosCpu *cpu) {
    int size = word_size(cpu);
    uint16_t frame_size = fetch16(cpu);
    uint8_t level = fetch8(cpu) & 0x1F;
    push(cpu, size, get_register(cpu, DOS_BP, size));
    uint32_t frame = get_register(cpu, DOS_SP, size);
    if (level > 0) {
        uint32_t bp = get_register(cpu, DOS_BP, size);
        for (int i = 1; i < level; i++) {
            bp = (bp - size) & 0xFFFF;
            push(cpu, size, read_memory(cpu, cpu->segments[DOS_SS], bp, size));
        }
        push(cpu, size, frame);
    }
    set_register(cpu, DOS_BP, size, frame);
    dos_cpu_set_reg16(cpu, DOS_SP, (uint16_t)(dos_cpu_reg16(cpu, DOS_SP) - frame_size));
}

/* E0h-E3h: LOOPNE, LOOPE, LOOP and JCXZ, counting with CX, or ECX under 67h. */
static void loop(DosCpu *cpu, uint8_t opcode) {
    int8_t displacement = fetch_signed8(cpu);
    int size = cpu->address_32 ? 4 : 2;
    uint32_t count = get_register(cpu, DOS_CX, size);
    bool jumps;
    if (opcode == 0xE3) {
        jumps = count == 0;
    } else {
        count = (count - 1) & dos_alu_size_mask(size);
        set_register(cpu, DOS_CX, size, count);
        bool zero = cpu->flags & DOS_FLAG_ZF;
        jumps = count != 0 && (opcode == 0xE2 || (opcode == 0xE1) == zero);
    }
    if (jumps) {
        cpu->ip = (uint16_t)(cpu->ip + displacement);
    }
}

/* ------------------------------------------------------------------ the 0Fh map (386) */

/* BT, BTS, BTR, BTC (`kind` 0 to 3): copy a bit to CF, then leave, set, clear or flip it.
   With a register as the bit index and a memory operand, the index is signed and may reach
   outside the addressed word: it first selects a word or dword relative to the address. */
static void bit_test(DosCpu *cpu, int kind, uint32_t bit, int size, bool index_from_register) {
    int bits = size * 8;
    if (!cpu->operand_is_register && index_from_register) {
        int64_t signed_bit = sign_extend(bit, size);
        int64_t word_index = signed_bit >> (size == 4 ? 5 : 4);     /* rounds towards -inf */
        cpu->ea_offset = (uint32_t)(cpu->ea_offset + word_index * size) & 0xFFFF;
    }
    bit &= (uint32_t)bits - 1;
    uint32_t value = read_rm(cpu, size);
    set_flag(cpu, DOS_FLAG_CF, (value >> bit) & 1);
    switch (kind) {
    case 0: return;
    case 1: value |= 1u << bit; break;
    case 2: value &= ~(1u << bit); break;
    default: value ^= 1u << bit; break;
    }
    write_rm(cpu, size, value);
}

static int lowest_set_bit(uint32_t value) {
    int index = 0;
    while ((value & 1) == 0) {
        value >>= 1;
        index++;
    }
    return index;
}

static int highest_set_bit(uint32_t value) {
    int index = 31;
    while ((value & 0x80000000u) == 0) {
        value <<= 1;
        index--;
    }
    return index;
}

[[nodiscard]] static bool reject_0f(DosCpu *cpu, uint8_t opcode) {
    const char *name = nullptr;
    switch (opcode) {
    case 0xA2: name = "cpuid"; break;
    case 0xB0: case 0xB1: name = "cmpxchg"; break;
    case 0xC0: case 0xC1: name = "xadd"; break;
    case 0x08: name = "invd"; break;
    case 0x09: name = "wbinvd"; break;
    }
    if (name == nullptr && opcode >= 0xC8 && opcode <= 0xCF) {
        name = "bswap";
    }
    if (name != nullptr) {
        return raise_fault(cpu, DOS_FAULT_UNSUPPORTED,
                           "%s (0Fh %02Xh) e de 486 ou posterior: o emulador e um 386 em modo "
                           "real", name, opcode);
    }
    switch (opcode) {
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x06:
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x26:
        return raise_fault(cpu, DOS_FAULT_UNSUPPORTED,
                           "instrucao de sistema (0Fh %02Xh: tabelas de descritores, registradores "
                           "de controle/depuracao, modo protegido) nao suportada: o emulador roda "
                           "o 386 so em modo real", opcode);
    }
    return raise_fault(cpu, DOS_FAULT_INVALID, "opcode invalido 0Fh %02Xh", opcode);
}

[[nodiscard]] static bool execute_0f(DosCpu *cpu) {
    uint8_t opcode = fetch8(cpu);
    int size = word_size(cpu);
    int reg;

    if (opcode >= 0x80 && opcode <= 0x8F) {         /* Jcc near */
        uint32_t displacement = fetch_immediate(cpu, size);
        if (dos_alu_condition(opcode & 0x0F, cpu->flags)) {
            return set_ip(cpu, cpu->ip + displacement, size);
        }
        return true;
    }
    if (opcode >= 0x90 && opcode <= 0x9F) {         /* SETcc */
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        write_rm(cpu, 1, dos_alu_condition(opcode & 0x0F, cpu->flags) ? 1 : 0);
        return true;
    }

    switch (opcode) {
    case 0xA0:      /* PUSH FS */
    case 0xA8:      /* PUSH GS */
        cpu->used_32bit = true;
        push(cpu, size, cpu->segments[opcode == 0xA0 ? DOS_FS : DOS_GS]);
        return true;
    case 0xA1:      /* POP FS */
    case 0xA9:      /* POP GS */
        cpu->used_32bit = true;
        cpu->segments[opcode == 0xA1 ? DOS_FS : DOS_GS] = (uint16_t)pop(cpu, size);
        return true;
    case 0xA3:      /* BT r/m, reg */
    case 0xAB:      /* BTS */
    case 0xB3:      /* BTR */
    case 0xBB:      /* BTC */
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        bit_test(cpu, (opcode >> 3) & 3, get_register(cpu, reg, size), size, true);
        return true;
    case 0xBA:      /* BT, BTS, BTR, BTC r/m, imm8 */
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        if (reg < 4) {
            return raise_fault(cpu, DOS_FAULT_INVALID, "codificacao invalida 0Fh BAh /%d", reg);
        }
        bit_test(cpu, reg - 4, fetch8(cpu), size, false);
        return true;
    case 0xA4:      /* SHLD r/m, reg, imm8 */
    case 0xA5:      /* SHLD r/m, reg, CL */
    case 0xAC:      /* SHRD r/m, reg, imm8 */
    case 0xAD: {    /* SHRD r/m, reg, CL */
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        bool by_immediate = opcode == 0xA4 || opcode == 0xAC;
        uint8_t count = by_immediate ? fetch8(cpu) : dos_cpu_reg8(cpu, 1);
        uint32_t result = dos_alu_double_shift(opcode >= 0xAC, read_rm(cpu, size),
                                               get_register(cpu, reg, size), count, size,
                                               &cpu->flags);
        write_rm(cpu, size, result);
        return true;
    }
    case 0xAF:      /* IMUL reg, r/m */
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        store_truncated_product(cpu, reg,
                                sign_extend(get_register(cpu, reg, size), size)
                                    * sign_extend(read_rm(cpu, size), size),
                                size);
        return true;
    case 0xB2: return load_far_pointer(cpu, DOS_SS, "les/lds/lss/lfs/lgs");
    case 0xB4: return load_far_pointer(cpu, DOS_FS, "les/lds/lss/lfs/lgs");
    case 0xB5: return load_far_pointer(cpu, DOS_GS, "les/lds/lss/lfs/lgs");
    case 0xB6:      /* MOVZX reg, r/m8 */
    case 0xB7:      /* MOVZX reg, r/m16 */
    case 0xBE:      /* MOVSX reg, r/m8 */
    case 0xBF: {    /* MOVSX reg, r/m16 */
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        int source_size = (opcode & 1) ? 2 : 1;
        uint32_t value = read_rm(cpu, source_size);
        if (opcode >= 0xBE) {
            value = (uint32_t)sign_extend(value, source_size);
        }
        set_register(cpu, reg, size, value);
        return true;
    }
    case 0xBC:      /* BSF */
    case 0xBD: {    /* BSR */
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        uint32_t value = read_rm(cpu, size);
        if (value == 0) {
            cpu->flags |= DOS_FLAG_ZF;      /* the destination keeps its value */
            return true;
        }
        cpu->flags &= ~DOS_FLAG_ZF;
        int index = opcode == 0xBC ? lowest_set_bit(value) : highest_set_bit(value);
        set_register(cpu, reg, size, (uint32_t)index);
        return true;
    }
    default:
        return reject_0f(cpu, opcode);
    }
}

/* ------------------------------------------------------------------ the one-byte opcodes */

/* Runs of opcodes that share one rule are dispatched first; then each other opcode. */
[[nodiscard]] static bool execute(DosCpu *cpu, uint8_t opcode) {
    int size = word_size(cpu);
    int low_bits = opcode & 7;     /* the register, in the runs below */

    if (opcode < 0x40 && (opcode & 7) < 6) {
        return arithmetic_instruction(cpu, opcode);
    }
    if (opcode >= 0x40 && opcode <= 0x4F) {         /* INC reg, DEC reg */
        uint32_t value = get_register(cpu, low_bits, size);
        bool is_decrement = opcode >= 0x48;
        set_register(cpu, low_bits, size,
                     dos_alu_increment(value, is_decrement, size, &cpu->flags));
        return true;
    }
    if (opcode >= 0x50 && opcode <= 0x57) {         /* PUSH reg: PUSH SP pushes the old SP */
        push(cpu, size, get_register(cpu, low_bits, size));
        return true;
    }
    if (opcode >= 0x58 && opcode <= 0x5F) {         /* POP reg */
        uint32_t value = pop(cpu, size);
        set_register(cpu, low_bits, size, value);
        return true;
    }
    if (opcode >= 0x70 && opcode <= 0x7F) {         /* Jcc rel8 */
        int8_t displacement = fetch_signed8(cpu);
        if (dos_alu_condition(opcode & 0x0F, cpu->flags)) {
            cpu->ip = (uint16_t)(cpu->ip + displacement);
        }
        return true;
    }
    if (opcode >= 0x91 && opcode <= 0x97) {         /* XCHG accumulator, reg */
        uint32_t value = get_register(cpu, DOS_AX, size);
        set_register(cpu, DOS_AX, size, get_register(cpu, low_bits, size));
        set_register(cpu, low_bits, size, value);
        return true;
    }
    if (opcode >= 0xB0 && opcode <= 0xB7) {         /* MOV reg8, imm8 */
        dos_cpu_set_reg8(cpu, low_bits, fetch8(cpu));
        return true;
    }
    if (opcode >= 0xB8 && opcode <= 0xBF) {         /* MOV reg, imm */
        set_register(cpu, low_bits, size, fetch_immediate(cpu, size));
        return true;
    }
    if (opcode >= 0xD8 && opcode <= 0xDF) {
        return raise_fault(cpu, DOS_FAULT_UNSUPPORTED,
                           "instrucao de ponto flutuante (x87) nao suportada pelo emulador");
    }
    int reg;
    switch (opcode) {
    case 0x06:      /* PUSH ES */
    case 0x0E:      /* PUSH CS */
    case 0x16:      /* PUSH SS */
    case 0x1E:      /* PUSH DS */
        push(cpu, size, cpu->segments[opcode >> 3]);
        return true;
    case 0x07:      /* POP ES */
    case 0x17:      /* POP SS */
    case 0x1F:      /* POP DS */
        cpu->segments[opcode >> 3] = (uint16_t)pop(cpu, size);
        return true;
    case 0x0F:
        return execute_0f(cpu);
    case 0x27: decimal_adjust(cpu, false); return true;    /* DAA */
    case 0x2F: decimal_adjust(cpu, true); return true;     /* DAS */
    case 0x37: ascii_adjust(cpu, false); return true;      /* AAA */
    case 0x3F: ascii_adjust(cpu, true); return true;       /* AAS */

    case 0x60: {    /* PUSHA: SP is pushed with the value it had before the first push */
        uint32_t sp = get_register(cpu, DOS_SP, size);
        for (int index = DOS_AX; index <= DOS_DI; index++) {
            push(cpu, size, index == DOS_SP ? sp : get_register(cpu, index, size));
        }
        return true;
    }
    case 0x61:      /* POPA: the saved SP is skipped */
        for (int index = DOS_DI; index >= DOS_AX; index--) {
            uint32_t value = pop(cpu, size);
            if (index != DOS_SP) {
                set_register(cpu, index, size, value);
            }
        }
        return true;
    case 0x62: {    /* BOUND: interrupt 5 when the signed index is outside [low, high] */
        if (!decode_modrm(cpu, &reg) || !require_memory_operand(cpu, "bound")) {
            return false;
        }
        int64_t low = sign_extend(dos_cpu_read16(cpu, cpu->ea_segment, cpu->ea_offset), 2);
        int64_t high = sign_extend(dos_cpu_read16(cpu, cpu->ea_segment, cpu->ea_offset + 2), 2);
        int64_t index = sign_extend(dos_cpu_reg16(cpu, (DosRegister)reg), 2);
        if (index < low || index > high) {
            return interrupt_at_instruction(cpu, 5);
        }
        return true;
    }
    case 0x68:      /* PUSH imm */
        push(cpu, size, fetch_immediate(cpu, size));
        return true;
    case 0x6A:      /* PUSH imm8, sign-extended */
        push(cpu, size, (uint32_t)fetch_signed8(cpu) & dos_alu_size_mask(size));
        return true;
    case 0x69:      /* IMUL reg, r/m, imm */
    case 0x6B: {    /* IMUL reg, r/m, imm8 */
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        int64_t multiplicand = sign_extend(read_rm(cpu, size), size);
        int64_t multiplier = opcode == 0x6B ? fetch_signed8(cpu)
                                            : sign_extend(fetch_immediate(cpu, size), size);
        store_truncated_product(cpu, reg, multiplicand * multiplier, size);
        return true;
    }
    case 0x6C: case 0x6D: case 0x6E: case 0x6F:
    case 0xA4: case 0xA5: case 0xA6: case 0xA7:
    case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
        return string_instruction(cpu, opcode);

    case 0x80: case 0x81: case 0x82: case 0x83:
        return arithmetic_immediate(cpu, opcode);
    case 0x84:      /* TEST r/m, reg */
    case 0x85: {
        int operand_size = (opcode & 1) ? size : 1;
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        dos_alu_arithmetic(DOS_ALU_AND, read_rm(cpu, operand_size),
                           get_register(cpu, reg, operand_size), operand_size, &cpu->flags);
        return true;
    }
    case 0x86:      /* XCHG r/m, reg */
    case 0x87: {
        int operand_size = (opcode & 1) ? size : 1;
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        uint32_t value = read_rm(cpu, operand_size);
        write_rm(cpu, operand_size, get_register(cpu, reg, operand_size));
        set_register(cpu, reg, operand_size, value);
        return true;
    }
    case 0x88:      /* MOV r/m, reg */
    case 0x89:
    case 0x8A:      /* MOV reg, r/m */
    case 0x8B: {
        int operand_size = (opcode & 1) ? size : 1;
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        if (opcode & 2) {
            set_register(cpu, reg, operand_size, read_rm(cpu, operand_size));
        } else {
            write_rm(cpu, operand_size, get_register(cpu, reg, operand_size));
        }
        return true;
    }
    case 0x8C:
    case 0x8E:
        return move_segment(cpu, opcode);
    case 0x8D:      /* LEA: the offset itself, with no memory access */
        if (!decode_modrm(cpu, &reg) || !require_memory_operand(cpu, "lea")) {
            return false;
        }
        set_register(cpu, reg, size, cpu->ea_offset);
        return true;
    case 0x8F: {    /* POP r/m: the address is computed with SP already incremented */
        uint32_t value = pop(cpu, size);
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        write_rm(cpu, size, value);
        return true;
    }
    case 0x90:      /* NOP (XCHG AX, AX) */
        return true;

    case 0x98:      /* CBW, CWDE */
        set_register(cpu, DOS_AX, size, (uint32_t)sign_extend(get_register(cpu, DOS_AX, size / 2),
                                                              size / 2));
        return true;
    case 0x99: {    /* CWD, CDQ */
        bool is_negative = get_register(cpu, DOS_AX, size) >> (size * 8 - 1);
        set_register(cpu, DOS_DX, size, is_negative ? 0xFFFFFFFFu : 0);
        return true;
    }
    case 0x9A: {    /* CALL far ptr16:16/32 */
        uint32_t offset = fetch_immediate(cpu, size);
        uint16_t segment = fetch16(cpu);
        push(cpu, size, cpu->segments[DOS_CS]);
        push(cpu, size, cpu->ip);
        cpu->segments[DOS_CS] = segment;
        return set_ip(cpu, offset, size);
    }
    case 0x9B:      /* WAIT: there is no coprocessor to wait for */
        return true;
    case 0x9C:      /* PUSHF, PUSHFD */
        push(cpu, size, cpu->flags);
        return true;
    case 0x9D:      /* POPF, POPFD */
        cpu->flags = (uint16_t)((pop(cpu, size) & DOS_FLAGS_WRITABLE) | 0x0002);
        return true;
    case 0x9E:      /* SAHF */
        cpu->flags = (cpu->flags & 0xFF00) | (dos_cpu_reg8(cpu, 4) & 0xD5) | 0x0002;
        return true;
    case 0x9F:      /* LAHF */
        dos_cpu_set_reg8(cpu, 4, (uint8_t)cpu->flags);
        return true;
    case 0xA0: case 0xA1: case 0xA2: case 0xA3:
        return move_offset(cpu, opcode);
    case 0xA8:      /* TEST accumulator, imm */
    case 0xA9: {
        int operand_size = (opcode & 1) ? size : 1;
        dos_alu_arithmetic(DOS_ALU_AND, get_register(cpu, DOS_AX, operand_size),
                           fetch_immediate(cpu, operand_size), operand_size, &cpu->flags);
        return true;
    }

    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
        return shift_instruction(cpu, opcode);
    case 0xC2:      /* RET imm16: pops the return address, then imm16 bytes of arguments */
    case 0xC3: {    /* RET */
        uint16_t argument_bytes = opcode == 0xC2 ? fetch16(cpu) : 0;
        if (!set_ip(cpu, pop(cpu, size), size)) {
            return false;
        }
        dos_cpu_set_reg16(cpu, DOS_SP, (uint16_t)(dos_cpu_reg16(cpu, DOS_SP) + argument_bytes));
        return true;
    }
    case 0xC4: return load_far_pointer(cpu, DOS_ES, cpu->operand_32 ? "les/lds/lss/lfs/lgs"
                                                                    : "les/lds");
    case 0xC5: return load_far_pointer(cpu, DOS_DS, cpu->operand_32 ? "les/lds/lss/lfs/lgs"
                                                                    : "les/lds");
    case 0xC6:      /* MOV r/m, imm */
    case 0xC7: {
        int operand_size = (opcode & 1) ? size : 1;
        if (!decode_modrm(cpu, &reg)) {
            return false;
        }
        write_rm(cpu, operand_size, fetch_immediate(cpu, operand_size));
        return true;
    }
    case 0xC8:
        enter(cpu);
        return true;
    case 0xC9:      /* LEAVE */
        dos_cpu_set_reg16(cpu, DOS_SP, dos_cpu_reg16(cpu, DOS_BP));
        set_register(cpu, DOS_BP, size, pop(cpu, size));
        return true;
    case 0xCA:      /* RETF imm16 */
    case 0xCB: {    /* RETF */
        uint16_t argument_bytes = opcode == 0xCA ? fetch16(cpu) : 0;
        uint32_t offset = pop(cpu, size);
        cpu->segments[DOS_CS] = (uint16_t)pop(cpu, size);
        if (!set_ip(cpu, offset, size)) {
            return false;
        }
        dos_cpu_set_reg16(cpu, DOS_SP, (uint16_t)(dos_cpu_reg16(cpu, DOS_SP) + argument_bytes));
        return true;
    }
    case 0xCC: return dos_cpu_interrupt(cpu, 3);                    /* INT3 */
    case 0xCD: return dos_cpu_interrupt(cpu, fetch8(cpu));          /* INT n */
    case 0xCE:      /* INTO */
        if (cpu->flags & DOS_FLAG_OF) {
            return dos_cpu_interrupt(cpu, 4);
        }
        return true;
    case 0xCF: {    /* IRET, IRETD */
        uint32_t offset = pop(cpu, size);
        cpu->segments[DOS_CS] = (uint16_t)pop(cpu, size);
        cpu->flags = (uint16_t)((pop(cpu, size) & DOS_FLAGS_WRITABLE) | 0x0002);
        return set_ip(cpu, offset, size);
    }
    case 0xD4: {    /* AAM: AH = AL / base, AL = AL % base */
        uint8_t base = fetch8(cpu);
        if (base == 0) {
            return interrupt_at_instruction(cpu, 0);
        }
        uint8_t al = dos_cpu_reg8(cpu, 0);
        dos_cpu_set_reg16(cpu, DOS_AX, (uint16_t)((al / base) << 8 | (al % base)));
        dos_alu_set_sign_zero_parity(al % base, 1, &cpu->flags);
        return true;
    }
    case 0xD5: {    /* AAD: AL = AL + AH * base, AH = 0 */
        uint8_t base = fetch8(cpu);
        uint8_t al = (uint8_t)(dos_cpu_reg8(cpu, 0) + dos_cpu_reg8(cpu, 4) * base);
        dos_cpu_set_reg16(cpu, DOS_AX, al);
        dos_alu_set_sign_zero_parity(al, 1, &cpu->flags);
        return true;
    }
    case 0xD6:      /* SALC (undocumented): AL = CF ? FFh : 0 */
        dos_cpu_set_reg8(cpu, 0, (cpu->flags & DOS_FLAG_CF) ? 0xFF : 0);
        return true;
    case 0xD7: {    /* XLAT: AL = [BX + AL] */
        uint32_t base = cpu->address_32 ? cpu->regs[DOS_BX] : dos_cpu_reg16(cpu, DOS_BX);
        uint8_t al = dos_cpu_reg8(cpu, 0);
        dos_cpu_set_reg8(cpu, 0, dos_cpu_read8(cpu, data_segment(cpu), base + al));
        return true;
    }

    case 0xE0: case 0xE1: case 0xE2: case 0xE3:
        loop(cpu, opcode);
        return true;
    case 0xE4: case 0xE5: case 0xEC: case 0xED: {   /* IN accumulator, port */
        uint16_t port = opcode < 0xE8 ? fetch8(cpu) : dos_cpu_reg16(cpu, DOS_DX);
        int operand_size = (opcode & 1) ? size : 1;
        set_register(cpu, DOS_AX, operand_size, port_in(cpu, port, operand_size));
        return true;
    }
    case 0xE6: case 0xE7: case 0xEE: case 0xEF: {   /* OUT port, accumulator */
        uint16_t port = opcode < 0xE8 ? fetch8(cpu) : dos_cpu_reg16(cpu, DOS_DX);
        int operand_size = (opcode & 1) ? size : 1;
        port_out(cpu, port, operand_size, get_register(cpu, DOS_AX, operand_size));
        return true;
    }
    case 0xE8: {    /* CALL rel */
        uint32_t displacement = fetch_immediate(cpu, size);
        push(cpu, size, cpu->ip);
        return set_ip(cpu, cpu->ip + displacement, size);
    }
    case 0xE9: {    /* JMP rel */
        uint32_t displacement = fetch_immediate(cpu, size);
        return set_ip(cpu, cpu->ip + displacement, size);
    }
    case 0xEA: {    /* JMP far ptr16:16/32 */
        uint32_t offset = fetch_immediate(cpu, size);
        cpu->segments[DOS_CS] = fetch16(cpu);
        return set_ip(cpu, offset, size);
    }
    case 0xEB: {    /* JMP rel8 */
        int8_t displacement = fetch_signed8(cpu);
        cpu->ip = (uint16_t)(cpu->ip + displacement);
        return true;
    }
    case 0xF4:      /* HLT: with no hardware interrupt pending it simply goes on */
        return true;
    case 0xF5:      /* CMC */
        cpu->flags ^= DOS_FLAG_CF;
        return true;
    case 0xF6: case 0xF7:
        return unary_group(cpu, opcode);
    case 0xF8: set_flag(cpu, DOS_FLAG_CF, false); return true;     /* CLC */
    case 0xF9: set_flag(cpu, DOS_FLAG_CF, true); return true;      /* STC */
    case 0xFA: set_flag(cpu, DOS_FLAG_IF, false); return true;     /* CLI */
    case 0xFB: set_flag(cpu, DOS_FLAG_IF, true); return true;      /* STI */
    case 0xFC: set_flag(cpu, DOS_FLAG_DF, false); return true;     /* CLD */
    case 0xFD: set_flag(cpu, DOS_FLAG_DF, true); return true;      /* STD */
    case 0xFE:
        return byte_increment_group(cpu);
    case 0xFF:
        return word_group(cpu);
    default:        /* 63h (ARPL, protected mode only) and F1h; prefixes never get here */
        return raise_fault(cpu, DOS_FAULT_INVALID,
                           "opcode invalido %02Xh: o processador executou bytes que nao sao "
                           "instrucao (salto para dados ou para memoria nao inicializada?)",
                           opcode);
    }
}

/* ------------------------------------------------------------------ prefixes and step */

/* Reads prefix bytes until the opcode, which it returns. */
static uint8_t read_prefixes(DosCpu *cpu) {
    for (;;) {
        uint8_t byte = fetch8(cpu);
        switch (byte) {
        case 0x26: cpu->segment_override = DOS_ES; break;
        case 0x2E: cpu->segment_override = DOS_CS; break;
        case 0x36: cpu->segment_override = DOS_SS; break;
        case 0x3E: cpu->segment_override = DOS_DS; break;
        case 0x64: cpu->segment_override = DOS_FS; cpu->used_32bit = true; break;
        case 0x65: cpu->segment_override = DOS_GS; cpu->used_32bit = true; break;
        case 0x66: cpu->operand_32 = true; cpu->used_32bit = true; break;
        case 0x67: cpu->address_32 = true; cpu->used_32bit = true; break;
        case 0xF0: break;   /* LOCK: one processor, nothing to lock */
        case 0xF2:
        case 0xF3: cpu->repeat_prefix = byte; break;
        default: return byte;
        }
    }
}

DosStepResult dos_cpu_step(DosCpu *cpu) {
    cpu->start_cs = cpu->segments[DOS_CS];
    cpu->start_ip = cpu->ip;
    cpu->fetched = 0;
    cpu->stopped_by_bus = false;
    cpu->segment_override = -1;
    cpu->repeat_prefix = 0;
    cpu->operand_32 = false;
    cpu->address_32 = false;

    uint8_t opcode = read_prefixes(cpu);
    cpu->last_opcode = opcode;
    if (!execute(cpu, opcode)) {
        if (cpu->stopped_by_bus) {
            return DOS_STEP_STOPPED;
        }
        cpu->segments[DOS_CS] = cpu->start_cs;
        cpu->ip = cpu->start_ip;
        return DOS_STEP_FAULT;
    }
    cpu->instruction_count += 1;
    return DOS_STEP_OK;
}
