/*
 * dos/alu.h — the arithmetic of the x86: results and the FLAGS they leave behind.
 *
 * These functions know nothing about registers or memory. Each one takes operand values and
 * the current FLAGS, and returns the result with FLAGS updated the way an 80386 updates them.
 * Keeping them apart from the CPU lets the tests compare every operation against the real
 * processor of the host (tests/dos_oracle.c), and keeps the CPU's instruction code about
 * where operands come from and where results go.
 *
 * Operand sizes are in bytes: 1, 2 or 4. Operands must already fit in that size.
 */
#pragma once

#include <stdint.h>

constexpr uint16_t DOS_FLAG_CF = 0x0001;    /* carry */
constexpr uint16_t DOS_FLAG_PF = 0x0004;    /* parity of the low byte */
constexpr uint16_t DOS_FLAG_AF = 0x0010;    /* carry out of bit 3, for BCD */
constexpr uint16_t DOS_FLAG_ZF = 0x0040;    /* zero */
constexpr uint16_t DOS_FLAG_SF = 0x0080;    /* sign */
constexpr uint16_t DOS_FLAG_TF = 0x0100;    /* trap (single step) */
constexpr uint16_t DOS_FLAG_IF = 0x0200;    /* interrupts enabled */
constexpr uint16_t DOS_FLAG_DF = 0x0400;    /* string instructions go downwards */
constexpr uint16_t DOS_FLAG_OF = 0x0800;    /* signed overflow */

/* The flags an arithmetic instruction defines. */
constexpr uint16_t DOS_FLAGS_ARITHMETIC = DOS_FLAG_CF | DOS_FLAG_PF | DOS_FLAG_AF | DOS_FLAG_ZF
                                          | DOS_FLAG_SF | DOS_FLAG_OF;

/* The bits that exist in the 16-bit FLAGS of a 386 (IOPL and NT included). Bit 1 always reads
   as 1, so POPF and IRET store (value & DOS_FLAGS_WRITABLE) | 0x0002. */
constexpr uint16_t DOS_FLAGS_WRITABLE = 0x7FD5;

/* All bits of an operand of `size` bytes: FFh, FFFFh or FFFFFFFFh. */
static inline uint32_t dos_alu_size_mask(int size) {
    return size == 4 ? 0xFFFFFFFFu : (1u << (size * 8)) - 1;
}

/* In encoding order: the `reg` field of opcodes 80h-83h and bits 3-5 of opcodes 00h-3Dh. */
typedef enum : uint8_t {
    DOS_ALU_ADD, DOS_ALU_OR, DOS_ALU_ADC, DOS_ALU_SBB,
    DOS_ALU_AND, DOS_ALU_SUB, DOS_ALU_XOR, DOS_ALU_CMP,
} DosAluOperation;

/* In encoding order: the `reg` field of opcodes C0h, C1h and D0h-D3h. SAL is SHL. */
typedef enum : uint8_t {
    DOS_SHIFT_ROL, DOS_SHIFT_ROR, DOS_SHIFT_RCL, DOS_SHIFT_RCR,
    DOS_SHIFT_SHL, DOS_SHIFT_SHR, DOS_SHIFT_SAL, DOS_SHIFT_SAR,
} DosShiftOperation;

/* ADD, OR, ADC, SBB, AND, SUB, XOR or CMP of `a` and `b`. CMP returns the difference like SUB;
   the caller is the one that does not store it. */
uint32_t dos_alu_arithmetic(DosAluOperation operation, uint32_t a, uint32_t b, int size,
                            uint16_t *flags);

/* INC or DEC: like ADD or SUB of 1, except that CF keeps its value. */
uint32_t dos_alu_increment(uint32_t value, bool is_decrement, int size, uint16_t *flags);

/* Shifts and rotates. The count is masked to 5 bits as on the 386; a count of 0 changes
   nothing, not even FLAGS. */
uint32_t dos_alu_shift(DosShiftOperation operation, uint32_t value, uint8_t count, int size,
                       uint16_t *flags);

/* SHLD (is_right false) and SHRD: shifts `destination`, filling the vacated bits from
   `source`. Size 2 or 4; count masked to 5 bits. */
uint32_t dos_alu_double_shift(bool is_right, uint32_t destination, uint32_t source, uint8_t count,
                              int size, uint16_t *flags);

/* Sets SF, ZF and PF from a result and leaves the other flags alone (BCD adjustments). */
void dos_alu_set_sign_zero_parity(uint32_t result, int size, uint16_t *flags);

/* Whether condition `code` holds: the low 4 bits of Jcc (70h-7Fh) and SETcc. */
bool dos_alu_condition(uint8_t code, uint16_t flags);
