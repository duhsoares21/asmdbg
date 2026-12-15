/*
 * dos/disasm.h — turns the bytes at CS:IP into one line of NASM-style assembly.
 *
 * The debugger shows the instruction about to run and uses its kind for "step over": a CALL,
 * an INT or a REP string instruction is run to completion instead of entered. It covers the
 * same instructions as dos/cpu (8086, 80186, the 386 in real mode with 66h/67h, FS/GS and the
 * 0Fh map). Numbers are written as NASM writes them: decimal up to 9, 0x... above.
 *
 * Bytes that are not an instruction still decode to something ("db 0x63", "(invalida)"), so
 * the debugger can always show a line; the text is in the protocol and the UI shows it as is.
 */
#pragma once

#include <stdint.h>

typedef enum : uint8_t {
    DOS_INSTRUCTION_PLAIN,
    DOS_INSTRUCTION_CALL,
    DOS_INSTRUCTION_INT,
    DOS_INSTRUCTION_RET,
    DOS_INSTRUCTION_JMP,
    DOS_INSTRUCTION_JCC,
    DOS_INSTRUCTION_LOOP,
    DOS_INSTRUCTION_STRING,     /* only with a REP prefix: a plain MOVSB is PLAIN */
} DosInstructionKind;

typedef struct {
    uint8_t length;             /* bytes, prefixes included */
    DosInstructionKind kind;
    char text[96];
} DosInstruction;

/* Decodes the instruction at segment:offset of the 1 MiB `memory`. Offsets wrap within the
   segment, as the CPU fetches them. */
void dos_disasm_decode(const uint8_t *memory, uint16_t segment, uint16_t offset,
                       DosInstruction *instruction);

/* The kind as the protocol names it: "", "call", "int", "ret", "jmp", "jcc", "loop", "string". */
const char *dos_disasm_kind_name(DosInstructionKind kind);
