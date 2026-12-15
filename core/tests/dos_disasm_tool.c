/*
 * tests/dos_disasm_tool.c — decodes byte sequences with the C disassembler, for the
 * differential test in tests/test_core_dos_cpu.py.
 *
 *     dos_disasm_tool < cases > results
 *
 * Each input line is "OFFSET BYTES" in hex: the bytes are placed at 1000:OFFSET (wrapping
 * within the segment) on otherwise zero memory, and decoded there. Each output line is
 * "length<TAB>kind<TAB>text", which the pytest side compares with asmdbg/dos/disasm.py.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dos/cpu.h"
#include "dos/disasm.h"

static uint8_t memory[DOS_MEMORY_SIZE];

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    return (c | 0x20) - 'a' + 10;
}

int main(void) {
    static char line[1024];
    while (fgets(line, sizeof line, stdin) != nullptr) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '\0') {
            continue;
        }
        char *cursor = line;
        uint16_t offset = (uint16_t)strtoul(cursor, &cursor, 16);
        while (*cursor == ' ') {
            cursor++;
        }

        uint32_t written[64];
        size_t count = 0;
        for (uint32_t at = offset; cursor[0] != '\0' && cursor[1] != '\0' && count < 64;
             cursor += 2) {
            uint32_t linear = dos_cpu_linear(0x1000, at++);
            memory[linear] = (uint8_t)(hex_digit(cursor[0]) << 4 | hex_digit(cursor[1]));
            written[count++] = linear;
        }

        DosInstruction instruction;
        dos_disasm_decode(memory, 0x1000, offset, &instruction);
        printf("%d\t%s\t%s\n", instruction.length, dos_disasm_kind_name(instruction.kind),
               instruction.text);
        for (size_t i = 0; i < count; i++) {
            memory[written[i]] = 0;
        }
    }
    return 0;
}
