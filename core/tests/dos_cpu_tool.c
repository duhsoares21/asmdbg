/*
 * tests/dos_cpu_tool.c — runs instruction cases on the C CPU, for the differential test in
 * tests/test_core_dos_cpu.py.
 *
 *     dos_cpu_tool MEMORY_IMAGE < cases > results
 *
 * MEMORY_IMAGE holds the 1 MiB every case starts from. Each input line is one case, in hex:
 *
 *     EAX ECX EDX EBX ESP EBP ESI EDI ES CS SS DS FS GS IP FLAGS STEPS CODE
 *
 * CODE is the instruction bytes, written at CS:IP before the case runs. The tool executes up
 * to STEPS instructions, stopping at the first fault, and prints one line of tab-separated
 * fields: the registers, IP, FLAGS, instruction count and used_32bit; "ok" or the fault kind;
 * the fault message; every memory byte written (address=final value, by address); every port
 * write in order. The pytest side runs the same case on the Python CPU and requires the same
 * line. Interrupts always go through the vector table, and an IN reads a value made from the
 * port number, so both sides see the same machine.
 */
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "dos/cpu.h"

typedef struct {
    uint8_t memory[DOS_MEMORY_SIZE];
    bool was_written[DOS_MEMORY_SIZE];
    uint32_t written[DOS_MEMORY_SIZE];      /* addresses in was_written, in first-write order */
    size_t written_count;
    uint32_t sorted[DOS_MEMORY_SIZE];       /* the same addresses, ordered for printing */
    char port_log[1 << 20];                 /* REP OUTS can write thousands of times */
    size_t port_log_length;
} TestMachine;

static DosInterruptResult deliver_every_interrupt([[maybe_unused]] void *context,
                                                  [[maybe_unused]] uint8_t number) {
    return DOS_INTERRUPT_DELIVER;
}

static uint16_t port_value([[maybe_unused]] void *context, uint16_t port, bool is_word) {
    uint16_t value = (uint16_t)(port * 0x9E37u + 0x1234u);
    return is_word ? value : (uint8_t)value;
}

static void log_port_write(void *context, uint16_t port, uint16_t value, bool is_word) {
    TestMachine *machine = context;
    size_t room = sizeof machine->port_log - machine->port_log_length;
    int length = snprintf(machine->port_log + machine->port_log_length, room, "%s%X:%X:%d",
                          machine->port_log_length > 0 ? "," : "", port, value, is_word ? 1 : 0);
    if (length > 0 && (size_t)length < room) {
        machine->port_log_length += (size_t)length;
    }
}

static void note_write(void *context, uint32_t linear) {
    TestMachine *machine = context;
    if (!machine->was_written[linear]) {
        machine->was_written[linear] = true;
        machine->written[machine->written_count++] = linear;
    }
}

static int compare_addresses(const void *a, const void *b) {
    uint32_t left = *(const uint32_t *)a;
    uint32_t right = *(const uint32_t *)b;
    return left < right ? -1 : left > right;
}

/* Puts back the bytes the last case changed (code included), so the next one starts from
   the image again without copying the whole megabyte. */
static void restore_memory(TestMachine *machine, const uint8_t *image) {
    for (size_t i = 0; i < machine->written_count; i++) {
        uint32_t linear = machine->written[i];
        machine->memory[linear] = image[linear];
        machine->was_written[linear] = false;
    }
    machine->written_count = 0;
    machine->port_log_length = 0;
    machine->port_log[0] = '\0';
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    return (c | 0x20) - 'a' + 10;
}

static void run_case(TestMachine *machine, const uint8_t *image, char *line) {
    uint32_t fields[17];
    char *cursor = line;
    for (int i = 0; i < 17; i++) {
        fields[i] = (uint32_t)strtoul(cursor, &cursor, 16);
    }
    while (*cursor == ' ') {
        cursor++;
    }

    DosCpu cpu;
    dos_cpu_init(&cpu, machine->memory, (DosBus){
        .context = machine,
        .interrupt = deliver_every_interrupt,
        .port_in = port_value,
        .port_out = log_port_write,
    });
    for (int i = 0; i < 8; i++) {
        cpu.regs[i] = fields[i];
    }
    for (int i = 0; i < 6; i++) {
        cpu.segments[i] = (uint16_t)fields[8 + i];
    }
    cpu.ip = (uint16_t)fields[14];
    cpu.flags = (uint16_t)fields[15];

    /* The code is written like any other change, so the next case puts the bytes back. */
    for (uint32_t offset = cpu.ip; cursor[0] != '\0' && cursor[1] != '\0'; cursor += 2) {
        uint32_t linear = dos_cpu_linear(cpu.segments[DOS_CS], offset++);
        note_write(machine, linear);
        machine->memory[linear] = (uint8_t)(hex_digit(cursor[0]) << 4 | hex_digit(cursor[1]));
    }
    size_t code_bytes = machine->written_count;

    cpu.bus.before_write = note_write;
    DosStepResult result = DOS_STEP_OK;
    for (uint32_t step = 0; step < fields[16] && result == DOS_STEP_OK; step++) {
        result = dos_cpu_step(&cpu);
    }

    for (int i = 0; i < 8; i++) {
        printf("%X ", cpu.regs[i]);
    }
    for (int i = 0; i < 6; i++) {
        printf("%X ", cpu.segments[i]);
    }
    printf("%X %X %llu %d\t", cpu.ip, cpu.flags, (unsigned long long)cpu.instruction_count,
           cpu.used_32bit ? 1 : 0);
    if (result == DOS_STEP_FAULT) {
        printf("%s\t%s\t", dos_cpu_fault_kind_name(cpu.fault.kind), cpu.fault.message);
    } else {
        printf("ok\t\t");
    }

    /* Bytes written by the instructions: the code bytes count only if an instruction wrote
       them again. */
    uint32_t *sorted = machine->sorted;
    size_t sorted_count = 0;
    for (size_t i = code_bytes; i < machine->written_count; i++) {
        sorted[sorted_count++] = machine->written[i];
    }
    qsort(sorted, sorted_count, sizeof *sorted, compare_addresses);
    for (size_t i = 0; i < sorted_count; i++) {
        printf("%s%X=%X", i > 0 ? "," : "", sorted[i], machine->memory[sorted[i]]);
    }
    printf("\t%s\n", machine->port_log);
    restore_memory(machine, image);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: dos_cpu_tool MEMORY_IMAGE < cases\n");
        return 2;
    }
    Arena arena;
    arena_init(&arena, DOS_MEMORY_SIZE + 4096);
    Str image;
    Error error;
    if (!file_read_all(&arena, str_from_cstr(argv[1]), &image, &error)) {
        fprintf(stderr, "%s\n", error.message);
        return 1;
    }
    if (image.length != DOS_MEMORY_SIZE) {
        fprintf(stderr, "the memory image must have exactly 1 MiB\n");
        return 1;
    }

    static TestMachine machine;
    memcpy(machine.memory, image.data, DOS_MEMORY_SIZE);
    _setmode(_fileno(stdout), _O_BINARY);

    static char line[4096];
    while (fgets(line, sizeof line, stdin) != nullptr) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] != '\0') {
            run_case(&machine, (const uint8_t *)image.data, line);
        }
    }
    arena_free(&arena);
    return 0;
}
