/*
 * tests/test_dos_machine.c — the machine with small programs given as bytes: loading, DOS and
 * BIOS output, waiting for keys, faults, the history, watchpoints, and a stop request from
 * another thread. tests/test_core_dos_machine.py compares much more against the Python
 * machine; these cases pin the behaviour down without NASM or Python.
 *
 * TEST_TEMP_DIR (the tests' build folder) is the machine's current folder.
 */
#include <string.h>

#include "base/clock.h"
#include "base/thread.h"
#include "dos/machine.h"
#include "tests/check.h"

static DosMachine machine;

static const DosRunUntil NO_UNTIL = { 0 };

static void start(const uint8_t *program, size_t length, Str args, bool blocking_input) {
    dos_machine_init(&machine, STR_LIT(TEST_TEMP_DIR), false, blocking_input);
    Error error;
    CHECK(dos_machine_load_com(&machine, program, length, args, STR_LIT("teste.com"), &error));
}

static uint32_t psp_linear(uint16_t offset) {
    return ((uint32_t)DOS_PSP_SEGMENT << 4) + offset;
}

/* mov ah, 09h / mov dx, 010Ch / int 21h / mov ax, 4C03h / int 21h / "oi$" */
static const uint8_t HELLO[] = { 0xB4, 0x09, 0xBA, 0x0C, 0x01, 0xCD, 0x21,
                                 0xB8, 0x03, 0x4C, 0xCD, 0x21, 'o', 'i', 0x82, '$' };

static void test_hello(void) {
    start(HELLO, sizeof HELLO, STR_LIT(""), false);
    DosRunStop stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_EXITED && stop.exit_code == 3 && stop.message[0] == '\0');
    CHECK(machine.exited && machine.cpu.instruction_count == 4);

    Arena arena;
    arena_init(&arena, 4096);
    CHECK_STR(dos_machine_output_text(&machine, &arena), STR_LIT("oi\xC3\xA9"));
    CHECK_STR(dos_machine_screen_line(&machine, &arena, 0), STR_LIT("oi\xC3\xA9"));
    CHECK_STR(dos_machine_screen_line(&machine, &arena, 1), STR_LIT(""));
    int row;
    int column;
    dos_machine_cursor(&machine, &row, &column);
    CHECK(row == 0 && column == 3);

    stop = dos_machine_run(&machine, 0, true, NO_UNTIL);    /* an exited program stays so */
    CHECK(stop.reason == DOS_STOP_EXITED && stop.exit_code == 3);
    arena_free(&arena);
    dos_machine_free(&machine);
}

static void test_initial_state_like_dos(void) {
    static const uint8_t nop[] = { 0x90 };
    start(nop, sizeof nop, STR_LIT("abc"), false);
    const DosCpu *cpu = &machine.cpu;
    CHECK(cpu->segments[DOS_CS] == DOS_PSP_SEGMENT && cpu->ip == 0x100);
    CHECK(dos_cpu_reg16(cpu, DOS_SP) == 0xFFFE && dos_cpu_reg16(cpu, DOS_CX) == 0x00FF);
    CHECK(cpu->flags == 0x0202);
    const uint8_t *memory = machine.memory;
    CHECK(memory[psp_linear(0)] == 0xCD && memory[psp_linear(1)] == 0x20);
    CHECK(memory[psp_linear(0x80)] == 4 && memcmp(memory + psp_linear(0x81), " abc\r", 5) == 0);
    CHECK(memory[psp_linear(0xFFFE)] == 0 && memory[psp_linear(0xFFFF)] == 0);
    const char *env = (const char *)memory + ((uint32_t)DOS_ENV_SEGMENT << 4);
    CHECK(strcmp(env, "COMSPEC=C:\\COMMAND.COM") == 0);
    CHECK(strcmp(env + 38, "TESTE.COM") == 0);               /* the program name, in capitals */
    CHECK(machine.block_count == 1 && machine.blocks[0].paragraphs == 0xA000 - 0x0800);
    CHECK(dos_machine_video_mode(&machine) == 3 && dos_machine_columns(&machine) == 80);
    dos_machine_free(&machine);
}

/* mov ah, 00h / int 16h / mov ah, 4Ch / int 21h: exits with the key's character. */
static const uint8_t READ_KEY[] = { 0xB4, 0x00, 0xCD, 0x16, 0xB4, 0x4C, 0xCD, 0x21 };

static void test_waiting_for_a_key_rewinds(void) {
    start(READ_KEY, sizeof READ_KEY, STR_LIT(""), false);
    DosRunStop stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_INPUT);
    CHECK(machine.cpu.ip == 0x102);                         /* back on the INT 16h */
    dos_machine_feed_text(&machine, STR_LIT("A"));
    stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_EXITED && stop.exit_code == 'A');
    dos_machine_free(&machine);
}

static void interrupt_soon([[maybe_unused]] void *argument) {
    clock_sleep(0.1);
    dos_machine_interrupt(&machine);
}

static void test_interrupt_from_another_thread(void) {
    start(READ_KEY, sizeof READ_KEY, STR_LIT(""), true);
    Thread stopper;
    thread_start(&stopper, interrupt_soon, nullptr);
    DosRunStop stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    thread_join(&stopper);
    CHECK(stop.reason == DOS_STOP_INTERRUPTED);
    CHECK(machine.cpu.ip == 0x102);
    CHECK(atomic_load(&machine.waiting_input));     /* the program still waits for a key */
    dos_machine_free(&machine);
}

static void test_faults_say_what_happened(void) {
    /* xor bl, bl / div bl */
    static const uint8_t divide[] = { 0x30, 0xDB, 0xF6, 0xF3 };
    start(divide, sizeof divide, STR_LIT(""), false);
    DosRunStop stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_FAULT && strcmp(stop.fault_kind, "divide") == 0);
    CHECK(strstr(stop.message, "divisao por zero") != nullptr);
    CHECK(machine.cpu.ip == 0x102);                         /* on the DIV */
    dos_machine_free(&machine);

    static const uint8_t no_handler[] = { 0xCD, 0x60 };
    start(no_handler, sizeof no_handler, STR_LIT(""), false);
    stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_FAULT && strcmp(stop.fault_kind, "unsupported") == 0);
    CHECK(strncmp(stop.message, "INT 60h sem tratador", 20) == 0);
    dos_machine_free(&machine);

    /* int 3 / mov ax, 4C07h / int 21h: INT 3 stops, and the program goes on afterwards */
    static const uint8_t trap[] = { 0xCC, 0xB8, 0x07, 0x4C, 0xCD, 0x21 };
    start(trap, sizeof trap, STR_LIT(""), false);
    CHECK(dos_machine_run(&machine, 0, true, NO_UNTIL).reason == DOS_STOP_INT3);
    stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_EXITED && stop.exit_code == 7);
    dos_machine_free(&machine);
}

static void test_history_undoes_memory_registers_and_keys(void) {
    /* mov byte [0200h], 55h / mov ah, 0 / int 16h / mov [0201h], al / int 20h */
    static const uint8_t program[] = { 0xC6, 0x06, 0x00, 0x02, 0x55, 0xB4, 0x00, 0xCD, 0x16,
                                       0xA2, 0x01, 0x02, 0xCD, 0x20 };
    start(program, sizeof program, STR_LIT(""), false);
    dos_machine_enable_history(&machine, 100);
    dos_machine_feed_text(&machine, STR_LIT("k"));
    uint32_t data = psp_linear(0x200);
    DosRunStop stop = dos_machine_run(&machine, 4, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_STEP);
    CHECK(machine.memory[data] == 0x55 && machine.memory[data + 1] == 'k');
    CHECK(dos_machine_history_count(&machine) == 4 && !dos_machine_has_key(&machine));

    uint16_t cs;
    uint16_t ip;
    CHECK(dos_machine_history_at(&machine, 2, &cs, &ip) && ip == 0x107);
    CHECK(dos_machine_undo(&machine) == nullptr);           /* mov [0201h], al */
    CHECK(machine.memory[data + 1] == 0 && machine.cpu.ip == 0x109);
    CHECK(dos_machine_undo(&machine) == nullptr);           /* int 16h: the key comes back */
    CHECK(dos_machine_has_key(&machine) && machine.cpu.ip == 0x107);
    CHECK(dos_machine_undo(&machine) == nullptr);
    CHECK(dos_machine_undo(&machine) == nullptr);
    CHECK(machine.memory[data] == 0 && machine.cpu.ip == 0x100);
    CHECK(machine.cpu.instruction_count == 0);
    CHECK(strcmp(dos_machine_undo(&machine),
                 "o historico acabou: nao ha instrucao anterior guardada") == 0);

    stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_EXITED && machine.memory[data + 1] == 'k');
    dos_machine_free(&machine);
}

static void test_watchpoints_stop_after_the_access(void) {
    /* mov byte [0200h], 1 / mov al, [0202h] / int 20h */
    static const uint8_t program[] = { 0xC6, 0x06, 0x00, 0x02, 0x01, 0xA0, 0x02, 0x02,
                                       0xCD, 0x20 };
    start(program, sizeof program, STR_LIT(""), false);
    DosWatch watches[] = {
        { .id = 7, .start = psp_linear(0x200), .size = 2, .kind = DOS_WATCH_WRITE },
        { .id = 8, .start = psp_linear(0x202), .size = 1, .kind = DOS_WATCH_READ },
    };
    dos_machine_set_watches(&machine, watches, 2);
    DosRunStop stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_WATCH && machine.watch_hit.id == 7);
    CHECK(!machine.watch_hit.is_read && machine.watch_hit.old[0] == 0);
    CHECK(machine.memory[psp_linear(0x200)] == 1 && machine.cpu.ip == 0x105);
    stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_WATCH && machine.watch_hit.id == 8 && machine.watch_hit.is_read);
    CHECK(dos_machine_run(&machine, 0, true, NO_UNTIL).reason == DOS_STOP_EXITED);
    dos_machine_free(&machine);
}

static void test_breakpoints(void) {
    start(HELLO, sizeof HELLO, STR_LIT(""), false);
    dos_machine_set_breakpoint(&machine, psp_linear(0x100), true);
    dos_machine_set_breakpoint(&machine, psp_linear(0x107), true);
    CHECK(dos_machine_run(&machine, 0, false, NO_UNTIL).reason == DOS_STOP_BREAKPOINT);
    CHECK(machine.cpu.ip == 0x100);
    CHECK(dos_machine_run(&machine, 0, true, NO_UNTIL).reason == DOS_STOP_BREAKPOINT);
    CHECK(machine.cpu.ip == 0x107);
    dos_machine_set_breakpoint(&machine, psp_linear(0x107), false);
    CHECK(!dos_machine_has_breakpoint(&machine, psp_linear(0x107)));
    CHECK(dos_machine_run(&machine, 0, true, NO_UNTIL).reason == DOS_STOP_EXITED);
    dos_machine_free(&machine);
}

static void test_load_errors_and_tables(void) {
    static uint8_t too_big[0xFF00];
    dos_machine_init(&machine, STR_LIT(TEST_TEMP_DIR), false, false);
    Error error;
    CHECK(!dos_machine_load_com(&machine, too_big, sizeof too_big, STR_LIT(""), STR_LIT("x"),
                                &error));
    CHECK_STR(str_from_cstr(error.message),
              STR_LIT("programa .COM grande demais (65280 bytes; o limite e 65278)"));
    CHECK(!dos_machine_load_exe(&machine, too_big, 64, STR_LIT(""), STR_LIT("x"), &error));
    CHECK(!dos_machine_set_speed(&machine, 5000, &error));
    CHECK_STR(str_from_cstr(error.message), STR_LIT("velocidade entre 1% e 1000% (ou maxima)"));
    CHECK(dos_machine_set_speed(&machine, 50, &error) && machine.speed == 50);
    dos_machine_free(&machine);

    uint8_t ascii;
    uint8_t scan;
    CHECK(dos_machine_special_key(STR_LIT("f1"), &ascii, &scan) && ascii == 0 && scan == 0x3B);
    CHECK(!dos_machine_special_key(STR_LIT("f13"), &ascii, &scan));
    CHECK(strcmp(dos_machine_error_text(2), "arquivo nao encontrado") == 0);
    CHECK(dos_machine_error_text(7) == nullptr);
}

int main(void) {
    test_hello();
    test_initial_state_like_dos();
    test_waiting_for_a_key_rewinds();
    test_interrupt_from_another_thread();
    test_faults_say_what_happened();
    test_history_undoes_memory_registers_and_keys();
    test_watchpoints_stop_after_the_access();
    test_breakpoints();
    test_load_errors_and_tables();
    return check_exit_code();
}
