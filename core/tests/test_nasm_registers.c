/*
 * tests/test_nasm_registers.c — register names by shape. tests/test_core_nasm.py checks every
 * name of the Python table, and many that are not registers.
 */
#include "nasm/registers.h"
#include "tests/check.h"

static void check_register(const char *name, const char *family, NasmRegisterBank bank,
                           int width, bool is_high) {
    NasmRegister reg;
    CHECK(nasm_register_find(str_from_cstr(name), &reg));
    CHECK_STR(nasm_register_family(&reg), str_from_cstr(family));
    CHECK(reg.bank == bank && reg.width == width && reg.is_high == is_high);
}

static void test_general_purpose(void) {
    check_register("RAX", "rax", NASM_BANK_GPR, 64, false);
    check_register("ah", "rax", NASM_BANK_GPR, 8, true);
    check_register("sil", "rsi", NASM_BANK_GPR, 8, false);
    check_register("esp", "rsp", NASM_BANK_GPR, 32, false);
    check_register("r15d", "r15", NASM_BANK_GPR, 32, false);
    check_register("r8l", "r8", NASM_BANK_GPR, 8, false);
}

static void test_other_banks(void) {
    check_register("ymm17", "xmm17", NASM_BANK_YMM, 256, false);
    check_register("st", "st0", NASM_BANK_X87, 80, false);
    check_register("mm7", "mm7", NASM_BANK_MMX, 64, false);
    check_register("ds", "ds", NASM_BANK_SEGMENT, 16, false);
    check_register("cr8", "cr8", NASM_BANK_CONTROL, 64, false);
    check_register("rip", "rip", NASM_BANK_IP, 64, false);
}

static void test_not_registers(void) {
    static const char *const names[] = { "r7", "r16", "r08", "xmm32", "xmm01", "k8", "rbxl",
                                         "eip", "st8", "raxx", "", "label" };
    NasmRegister reg;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        CHECK(!nasm_register_find(str_from_cstr(names[i]), &reg));
    }
}

int main(void) {
    test_general_purpose();
    test_other_banks();
    test_not_registers();
    return check_exit_code();
}
