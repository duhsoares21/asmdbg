/*
 * tests/test_dos_alu.c — results and FLAGS of a few operations worked out by hand.
 *
 * The exhaustive check is tests/test_core_dos_cpu.py, which compares the whole CPU with the
 * Python one (itself checked against the real processor). These cases document the rules.
 */
#include "dos/alu.h"
#include "tests/check.h"

static void test_add_sets_carry_overflow_and_adjust(void) {
    uint16_t flags = 0x0002;
    CHECK(dos_alu_arithmetic(DOS_ALU_ADD, 0xFF, 0x01, 1, &flags) == 0x00);
    CHECK(flags == (0x0002 | DOS_FLAG_CF | DOS_FLAG_ZF | DOS_FLAG_AF | DOS_FLAG_PF));

    flags = 0x0002;
    CHECK(dos_alu_arithmetic(DOS_ALU_ADD, 0x7FFF, 0x0001, 2, &flags) == 0x8000);
    CHECK(flags == (0x0002 | DOS_FLAG_OF | DOS_FLAG_SF | DOS_FLAG_AF | DOS_FLAG_PF));
}

static void test_adc_and_sbb_use_the_carry(void) {
    uint16_t flags = DOS_FLAG_CF;
    CHECK(dos_alu_arithmetic(DOS_ALU_ADC, 0xFFFFFFFF, 0, 4, &flags) == 0);
    CHECK(flags & DOS_FLAG_CF);

    flags = DOS_FLAG_CF;
    CHECK(dos_alu_arithmetic(DOS_ALU_SBB, 0, 0, 2, &flags) == 0xFFFF);
    CHECK((flags & DOS_FLAG_CF) && (flags & DOS_FLAG_SF) && !(flags & DOS_FLAG_OF));
}

static void test_logic_clears_carry_overflow_and_adjust(void) {
    uint16_t flags = DOS_FLAGS_ARITHMETIC;
    CHECK(dos_alu_arithmetic(DOS_ALU_XOR, 0x5A, 0x5A, 1, &flags) == 0);
    CHECK(flags == (DOS_FLAG_ZF | DOS_FLAG_PF));
}

static void test_increment_keeps_the_carry(void) {
    uint16_t flags = DOS_FLAG_CF;
    CHECK(dos_alu_increment(0xFFFF, false, 2, &flags) == 0);
    CHECK((flags & DOS_FLAG_CF) && (flags & DOS_FLAG_ZF));
}

static void test_shifts(void) {
    uint16_t flags = 0;
    CHECK(dos_alu_shift(DOS_SHIFT_SHL, 0x81, 1, 1, &flags) == 0x02);
    CHECK((flags & DOS_FLAG_CF) && (flags & DOS_FLAG_OF));

    /* SAR by more than the size leaves copies of the sign bit. */
    flags = 0;
    CHECK(dos_alu_shift(DOS_SHIFT_SAR, 0x8000, 20, 2, &flags) == 0xFFFF);
    CHECK(flags & DOS_FLAG_CF);

    /* A count of 0 (after masking to 5 bits: 32 is 0) changes nothing, not even FLAGS. */
    flags = DOS_FLAG_ZF;
    CHECK(dos_alu_shift(DOS_SHIFT_SHR, 0x1234, 32, 2, &flags) == 0x1234);
    CHECK(flags == DOS_FLAG_ZF);

    /* RCL rotates through CF: 9 bits for a byte. */
    flags = DOS_FLAG_CF;
    CHECK(dos_alu_shift(DOS_SHIFT_RCL, 0x80, 1, 1, &flags) == 0x01);
    CHECK(flags & DOS_FLAG_CF);
}

static void test_double_shifts(void) {
    uint16_t flags = 0;
    CHECK(dos_alu_double_shift(false, 0x1234, 0xABCD, 4, 2, &flags) == 0x234A);
    flags = 0;
    CHECK(dos_alu_double_shift(true, 0x12345678, 0x9ABCDEF0, 8, 4, &flags) == 0xF0123456);
}

static void test_conditions(void) {
    CHECK(dos_alu_condition(0x4, DOS_FLAG_ZF));                     /* E */
    CHECK(!dos_alu_condition(0x5, DOS_FLAG_ZF));                    /* NE */
    CHECK(dos_alu_condition(0xC, DOS_FLAG_SF));                     /* L: SF != OF */
    CHECK(!dos_alu_condition(0xC, DOS_FLAG_SF | DOS_FLAG_OF));
    CHECK(dos_alu_condition(0xE, DOS_FLAG_ZF));                     /* LE */
    CHECK(dos_alu_condition(0x7, 0));                               /* A: neither CF nor ZF */
}

int main(void) {
    test_add_sets_carry_overflow_and_adjust();
    test_adc_and_sbb_use_the_carry();
    test_logic_clears_carry_overflow_and_adjust();
    test_increment_keeps_the_carry();
    test_shifts();
    test_double_shifts();
    test_conditions();
    return check_exit_code();
}
