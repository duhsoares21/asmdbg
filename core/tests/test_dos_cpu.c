/*
 * tests/test_dos_cpu.c — the CPU running small programs, with a bus that records interrupts.
 *
 * The exhaustive check is tests/test_core_dos_cpu.py (the whole instruction set against the
 * Python CPU). These cases show how the CPU is driven and pin down the behaviour the machine
 * and the debugger rely on: faults rewind CS:IP, a divide error returns to the division, and
 * the bus decides what an INT does.
 */
#include <string.h>

#include "dos/cpu.h"
#include "tests/check.h"

typedef struct {
    DosInterruptResult answer;      /* what the bus says to every interrupt */
    int interrupt_count;
    uint8_t last_interrupt;
} TestBus;

static uint8_t memory[DOS_MEMORY_SIZE];

static DosInterruptResult record_interrupt(void *context, uint8_t number) {
    TestBus *bus = context;
    bus->interrupt_count++;
    bus->last_interrupt = number;
    return bus->answer;
}

static uint16_t read_port([[maybe_unused]] void *context, [[maybe_unused]] uint16_t port,
                          bool is_word) {
    return is_word ? 0xFFFF : 0xFF;
}

static void write_port([[maybe_unused]] void *context, [[maybe_unused]] uint16_t port,
                       [[maybe_unused]] uint16_t value, [[maybe_unused]] bool is_word) {
}

/* A CPU about to run `code` at 1000:0100, with the stack at 2000:0200. */
static DosCpu cpu_with_code(TestBus *bus, const uint8_t *code, size_t length) {
    memset(memory, 0, sizeof memory);
    memcpy(memory + dos_cpu_linear(0x1000, 0x0100), code, length);
    DosCpu cpu;
    dos_cpu_init(&cpu, memory, (DosBus){
        .context = bus,
        .interrupt = record_interrupt,
        .port_in = read_port,
        .port_out = write_port,
    });
    cpu.segments[DOS_CS] = 0x1000;
    cpu.segments[DOS_DS] = 0x1000;
    cpu.segments[DOS_ES] = 0x1000;
    cpu.segments[DOS_SS] = 0x2000;
    cpu.ip = 0x0100;
    cpu.regs[DOS_SP] = 0x0200;
    return cpu;
}

static void test_runs_instructions_in_order(void) {
    TestBus bus = { .answer = DOS_INTERRUPT_DELIVER };
    const uint8_t code[] = {
        0xB8, 0x34, 0x12,               /* mov ax, 1234h */
        0x05, 0x01, 0x00,               /* add ax, 1 */
        0x66, 0xB9, 0x78, 0x56, 0x34, 0x12,     /* mov ecx, 12345678h */
    };
    DosCpu cpu = cpu_with_code(&bus, code, sizeof code);
    for (int i = 0; i < 3; i++) {
        CHECK(dos_cpu_step(&cpu) == DOS_STEP_OK);
    }
    CHECK(dos_cpu_reg16(&cpu, DOS_AX) == 0x1235);
    CHECK(cpu.regs[DOS_CX] == 0x12345678);
    CHECK(cpu.ip == 0x0100 + sizeof code);
    CHECK(cpu.instruction_count == 3);
    CHECK(cpu.used_32bit);
}

static void test_push_sp_pushes_the_old_value(void) {
    TestBus bus = { .answer = DOS_INTERRUPT_DELIVER };
    const uint8_t code[] = { 0x54 };    /* push sp */
    DosCpu cpu = cpu_with_code(&bus, code, sizeof code);
    CHECK(dos_cpu_step(&cpu) == DOS_STEP_OK);
    CHECK(dos_cpu_reg16(&cpu, DOS_SP) == 0x01FE);
    CHECK(dos_cpu_read16(&cpu, 0x2000, 0x01FE) == 0x0200);
}

static void test_divide_error_returns_to_the_division(void) {
    TestBus bus = { .answer = DOS_INTERRUPT_DELIVER };
    const uint8_t code[] = { 0x90, 0xF6, 0xF3 };    /* nop; div bl (BL = 0) */
    DosCpu cpu = cpu_with_code(&bus, code, sizeof code);
    dos_cpu_write16(&cpu, 0, 0, 0x0700);            /* interrupt 0 vector: 0000:0700 */
    dos_cpu_write16(&cpu, 0, 2, 0x0000);

    CHECK(dos_cpu_step(&cpu) == DOS_STEP_OK);
    CHECK(dos_cpu_step(&cpu) == DOS_STEP_OK);
    CHECK(bus.interrupt_count == 1 && bus.last_interrupt == 0);
    CHECK(cpu.segments[DOS_CS] == 0 && cpu.ip == 0x0700);
    CHECK(dos_cpu_read16(&cpu, 0x2000, 0x01FA) == 0x0101);     /* the pushed IP: the div */
}

static void test_fault_rewinds_to_the_instruction(void) {
    TestBus bus = { .answer = DOS_INTERRUPT_DELIVER };
    const uint8_t code[] = { 0x67, 0x8B, 0x03 };    /* mov ax, [ebx] */
    DosCpu cpu = cpu_with_code(&bus, code, sizeof code);
    cpu.regs[DOS_BX] = 0x10000;
    CHECK(dos_cpu_step(&cpu) == DOS_STEP_FAULT);
    CHECK(cpu.fault.kind == DOS_FAULT_GP);
    CHECK(strstr(cpu.fault.message, "00010000h") != nullptr);
    CHECK(cpu.ip == 0x0100);
    CHECK(cpu.instruction_count == 0);

    const uint8_t invalid[] = { 0xF1 };
    cpu = cpu_with_code(&bus, invalid, sizeof invalid);
    CHECK(dos_cpu_step(&cpu) == DOS_STEP_FAULT);
    CHECK(cpu.fault.kind == DOS_FAULT_INVALID);
    CHECK(strncmp(cpu.fault.message, "opcode invalido F1h", 19) == 0);
}

static void test_rep_movsb_copies_cx_bytes(void) {
    TestBus bus = { .answer = DOS_INTERRUPT_DELIVER };
    const uint8_t code[] = { 0xF3, 0xA4 };          /* rep movsb */
    DosCpu cpu = cpu_with_code(&bus, code, sizeof code);
    memcpy(memory + dos_cpu_linear(0x1000, 0x0300), "hello", 5);
    cpu.regs[DOS_SI] = 0x0300;
    cpu.regs[DOS_DI] = 0x0400;
    cpu.regs[DOS_CX] = 5;
    CHECK(dos_cpu_step(&cpu) == DOS_STEP_OK);
    CHECK(memcmp(memory + dos_cpu_linear(0x1000, 0x0400), "hello", 5) == 0);
    CHECK(dos_cpu_reg16(&cpu, DOS_CX) == 0);
    CHECK(dos_cpu_reg16(&cpu, DOS_SI) == 0x0305 && dos_cpu_reg16(&cpu, DOS_DI) == 0x0405);
}

static void test_the_bus_decides_what_int_does(void) {
    const uint8_t code[] = { 0xCD, 0x21 };          /* int 21h */

    TestBus handled = { .answer = DOS_INTERRUPT_HANDLED };
    DosCpu cpu = cpu_with_code(&handled, code, sizeof code);
    CHECK(dos_cpu_step(&cpu) == DOS_STEP_OK);
    CHECK(handled.last_interrupt == 0x21);
    CHECK(cpu.ip == 0x0102 && dos_cpu_reg16(&cpu, DOS_SP) == 0x0200);   /* nothing pushed */

    TestBus stop = { .answer = DOS_INTERRUPT_STOP };
    cpu = cpu_with_code(&stop, code, sizeof code);
    CHECK(dos_cpu_step(&cpu) == DOS_STEP_STOPPED);
    CHECK(cpu.instruction_count == 0);

    TestBus deliver = { .answer = DOS_INTERRUPT_DELIVER };
    cpu = cpu_with_code(&deliver, code, sizeof code);
    dos_cpu_write16(&cpu, 0, 0x21 * 4, 0x1234);
    dos_cpu_write16(&cpu, 0, 0x21 * 4 + 2, 0xF000);
    CHECK(dos_cpu_step(&cpu) == DOS_STEP_OK);
    CHECK(cpu.segments[DOS_CS] == 0xF000 && cpu.ip == 0x1234);
    CHECK(dos_cpu_reg16(&cpu, DOS_SP) == 0x01FA);
    CHECK(!(cpu.flags & 0x0200));       /* IF cleared on the way in */
}

int main(void) {
    test_runs_instructions_in_order();
    test_push_sp_pushes_the_old_value();
    test_divide_error_returns_to_the_division();
    test_fault_rewinds_to_the_instruction();
    test_rep_movsb_copies_cx_bytes();
    test_the_bus_decides_what_int_does();
    return check_exit_code();
}
