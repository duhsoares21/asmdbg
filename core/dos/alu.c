/*
 * dos/alu.c — results and FLAGS of the arithmetic instructions, as an 80386 computes them.
 *
 * The rules come from the Intel SDM vol. 2 entry of each instruction. Where Intel leaves a
 * flag undefined, the value here is what a real 386-class processor leaves, checked against
 * the host CPU by tests/test_dos_cpu.py: AF is cleared by logical operations and by shifts,
 * and a shift's OF is computed for every count, not only for a count of 1.
 */
#include "dos/alu.h"

#include <assert.h>

static uint32_t sign_bit(int size) {
    return 1u << (size * 8 - 1);
}

/* PF is set when the low byte of the result has an even number of 1 bits. */
static bool has_even_parity(uint32_t value) {
    uint8_t bits = (uint8_t)value;
    bits ^= bits >> 4;
    bits ^= bits >> 2;
    bits ^= bits >> 1;
    return (bits & 1) == 0;
}

static uint16_t sign_zero_parity(uint32_t result, int size) {
    uint16_t flags = 0;
    if (result & sign_bit(size)) {
        flags |= DOS_FLAG_SF;
    }
    if (result == 0) {
        flags |= DOS_FLAG_ZF;
    }
    if (has_even_parity(result)) {
        flags |= DOS_FLAG_PF;
    }
    return flags;
}

void dos_alu_set_sign_zero_parity(uint32_t result, int size, uint16_t *flags) {
    *flags = (*flags & ~(DOS_FLAG_SF | DOS_FLAG_ZF | DOS_FLAG_PF)) | sign_zero_parity(result, size);
}

uint32_t dos_alu_arithmetic(DosAluOperation operation, uint32_t a, uint32_t b, int size,
                            uint16_t *flags) {
    uint32_t mask = dos_alu_size_mask(size);
    uint32_t sign = sign_bit(size);
    uint32_t carry_in = (*flags & DOS_FLAG_CF) ? 1 : 0;
    uint16_t new_flags = *flags & ~DOS_FLAGS_ARITHMETIC;
    uint32_t result;

    switch (operation) {
    case DOS_ALU_ADD:
    case DOS_ALU_ADC: {
        uint64_t sum = (uint64_t)a + b + (operation == DOS_ALU_ADC ? carry_in : 0);
        result = (uint32_t)sum & mask;
        if (sum > mask) {
            new_flags |= DOS_FLAG_CF;
        }
        if ((a ^ result) & (b ^ result) & sign) {
            new_flags |= DOS_FLAG_OF;
        }
        break;
    }
    case DOS_ALU_SUB:
    case DOS_ALU_SBB:
    case DOS_ALU_CMP: {
        uint64_t subtrahend = (uint64_t)b + (operation == DOS_ALU_SBB ? carry_in : 0);
        result = (uint32_t)(a - subtrahend) & mask;
        if (subtrahend > a) {
            new_flags |= DOS_FLAG_CF;
        }
        if ((a ^ b) & (a ^ result) & sign) {
            new_flags |= DOS_FLAG_OF;
        }
        break;
    }
    case DOS_ALU_OR:
        result = a | b;
        break;
    case DOS_ALU_AND:
        result = a & b;
        break;
    default:        /* DOS_ALU_XOR */
        result = a ^ b;
        break;
    }

    bool is_add_or_subtract = operation != DOS_ALU_OR && operation != DOS_ALU_AND
                              && operation != DOS_ALU_XOR;
    if (is_add_or_subtract && ((a ^ b ^ result) & 0x10)) {
        new_flags |= DOS_FLAG_AF;
    }
    *flags = new_flags | sign_zero_parity(result, size);
    return result;
}

uint32_t dos_alu_increment(uint32_t value, bool is_decrement, int size, uint16_t *flags) {
    uint16_t carry = *flags & DOS_FLAG_CF;
    uint32_t result = dos_alu_arithmetic(is_decrement ? DOS_ALU_SUB : DOS_ALU_ADD, value, 1, size,
                                         flags);
    *flags = (*flags & ~DOS_FLAG_CF) | carry;
    return result;
}

/* ROL, ROR, RCL and RCR change only CF and OF. */
static uint32_t rotate(DosShiftOperation operation, uint32_t value, int count, int size,
                       uint16_t *flags) {
    int bits = size * 8;
    uint32_t mask = dos_alu_size_mask(size);
    uint32_t carry = (*flags & DOS_FLAG_CF) ? 1 : 0;
    uint32_t result = value;
    int amount = count % bits;

    switch (operation) {
    case DOS_SHIFT_ROL:
        if (amount != 0) {
            result = ((value << amount) | (value >> (bits - amount))) & mask;
        }
        carry = result & 1;
        break;
    case DOS_SHIFT_ROR:
        if (amount != 0) {
            result = ((value >> amount) | (value << (bits - amount))) & mask;
        }
        carry = (result >> (bits - 1)) & 1;
        break;
    case DOS_SHIFT_RCL:
        /* RCL and RCR rotate through CF: a ring of size+1 bits. */
        for (int i = 0; i < count % (bits + 1); i++) {
            uint32_t carry_out = (result >> (bits - 1)) & 1;
            result = ((result << 1) | carry) & mask;
            carry = carry_out;
        }
        break;
    case DOS_SHIFT_RCR:
        for (int i = 0; i < count % (bits + 1); i++) {
            uint32_t carry_out = result & 1;
            result = (result >> 1) | (carry << (bits - 1));
            carry = carry_out;
        }
        break;
    default:
        assert(false);
    }

    /* Left rotates: OF = top bit of the result xor CF. Right rotates: the two top bits. */
    uint32_t top = (result >> (bits - 1)) & 1;
    uint32_t overflow;
    if (operation == DOS_SHIFT_ROL || operation == DOS_SHIFT_RCL) {
        overflow = top ^ carry;
    } else {
        overflow = top ^ ((result >> (bits - 2)) & 1);
    }
    *flags = (*flags & ~(DOS_FLAG_CF | DOS_FLAG_OF)) | (carry ? DOS_FLAG_CF : 0)
             | (overflow ? DOS_FLAG_OF : 0);
    return result;
}

uint32_t dos_alu_shift(DosShiftOperation operation, uint32_t value, uint8_t count, int size,
                       uint16_t *flags) {
    int amount = count & 0x1F;
    if (amount == 0) {
        return value;
    }
    if (operation <= DOS_SHIFT_RCR) {
        return rotate(operation, value, amount, size, flags);
    }

    int bits = size * 8;
    uint32_t mask = dos_alu_size_mask(size);
    uint32_t top_of_value = (value >> (bits - 1)) & 1;
    uint32_t result;
    uint32_t carry;
    uint32_t overflow;

    if (operation == DOS_SHIFT_SHL || operation == DOS_SHIFT_SAL) {
        uint64_t shifted = (uint64_t)value << amount;
        result = (uint32_t)shifted & mask;
        carry = amount <= bits ? (uint32_t)(shifted >> bits) & 1 : 0;
        overflow = ((result >> (bits - 1)) & 1) ^ carry;
    } else if (operation == DOS_SHIFT_SHR) {
        result = amount < bits ? value >> amount : 0;
        carry = amount <= bits ? (value >> (amount - 1)) & 1 : 0;
        overflow = top_of_value;
    } else {
        /* SAR copies the sign bit into the vacated bits, so shifting by more than the size
           leaves only copies of it, in the result and in CF. (GCC defines >> of a negative
           number as this arithmetic shift.) */
        int64_t signed_value = top_of_value ? (int64_t)value - ((int64_t)1 << bits) : value;
        int effective = amount < bits ? amount : bits;
        result = (uint32_t)(signed_value >> effective) & mask;
        carry = amount <= bits ? (uint32_t)(signed_value >> (amount - 1)) & 1 : top_of_value;
        overflow = 0;
    }

    uint16_t new_flags = *flags & ~DOS_FLAGS_ARITHMETIC;
    if (carry) {
        new_flags |= DOS_FLAG_CF;
    }
    if (overflow) {
        new_flags |= DOS_FLAG_OF;
    }
    *flags = new_flags | sign_zero_parity(result, size);
    return result;
}

uint32_t dos_alu_double_shift(bool is_right, uint32_t destination, uint32_t source, uint8_t count,
                              int size, uint16_t *flags) {
    int amount = count & 0x1F;
    if (amount == 0) {
        return destination;
    }

    /* Both operands side by side in 64 bits; the result is a window of `bits` bits. With
       16-bit operands a count above 16 is undefined by Intel; the window then keeps sliding
       through the pair, which is what the 386 does. */
    int bits = size * 8;
    uint32_t mask = dos_alu_size_mask(size);
    uint32_t result;
    uint32_t carry;
    if (is_right) {
        uint64_t pair = ((uint64_t)source << bits) | destination;
        result = (uint32_t)(pair >> amount) & mask;
        carry = (uint32_t)(pair >> (amount - 1)) & 1;
    } else {
        uint64_t pair = ((uint64_t)destination << bits) | source;
        if (amount <= bits) {
            result = (uint32_t)(pair >> (bits - amount)) & mask;
        } else {
            result = (uint32_t)(pair << (amount - bits)) & mask;
        }
        carry = (uint32_t)(pair >> (2 * bits - amount)) & 1;
    }

    /* OF (defined by Intel only for a count of 1): the sign changed. AF is left alone. */
    uint16_t new_flags = *flags & ~(DOS_FLAG_CF | DOS_FLAG_OF | DOS_FLAG_SF | DOS_FLAG_ZF
                                    | DOS_FLAG_PF);
    if (carry) {
        new_flags |= DOS_FLAG_CF;
    }
    if ((result ^ destination) & sign_bit(size)) {
        new_flags |= DOS_FLAG_OF;
    }
    *flags = new_flags | sign_zero_parity(result, size);
    return result;
}

bool dos_alu_condition(uint8_t code, uint16_t flags) {
    bool sign_differs_from_overflow = ((flags & DOS_FLAG_SF) != 0) != ((flags & DOS_FLAG_OF) != 0);
    bool holds;
    switch ((code >> 1) & 7) {
    case 0: holds = flags & DOS_FLAG_OF; break;                     /* O */
    case 1: holds = flags & DOS_FLAG_CF; break;                     /* B, C */
    case 2: holds = flags & DOS_FLAG_ZF; break;                     /* E, Z */
    case 3: holds = flags & (DOS_FLAG_CF | DOS_FLAG_ZF); break;     /* BE */
    case 4: holds = flags & DOS_FLAG_SF; break;                     /* S */
    case 5: holds = flags & DOS_FLAG_PF; break;                     /* P */
    case 6: holds = sign_differs_from_overflow; break;              /* L */
    default: holds = (flags & DOS_FLAG_ZF) || sign_differs_from_overflow; break;   /* LE */
    }
    /* Odd codes are the negations: JNO, JNB, JNE... */
    return holds != ((code & 1) != 0);
}
