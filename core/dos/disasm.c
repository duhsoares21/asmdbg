/*
 * dos/disasm.c — the decoder behind dos_disasm_decode.
 *
 * decode_body follows the same order as the CPU's execute: the instructions without operands
 * first, then the runs of opcodes that share a format, then one opcode at a time. Operands
 * are assembled as text pieces: a register name, or a memory operand like "[es:bx+si+0x10]"
 * that decode_modrm builds once and the caller places, with "byte"/"word"/"dword" in front
 * when the size cannot be told from a register operand.
 *
 * Register widths are indexes into the name tables: 0 byte, 1 word, 2 dword.
 */
#include "dos/disasm.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "dos/cpu.h"

static const char *const REGISTER_NAMES[3][8] = {
    { "al", "cl", "dl", "bl", "ah", "ch", "dh", "bh" },
    { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di" },
    { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" },
};
static const char *const SEGMENT_NAMES[8] = { "es", "cs", "ss", "ds", "fs", "gs", "?", "?" };
static const char *const ARITHMETIC_NAMES[8] = {
    "add", "or", "adc", "sbb", "and", "sub", "xor", "cmp",
};
static const char *const SHIFT_NAMES[8] = {
    "rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar",
};
static const char *const UNARY_NAMES[8] = {
    "test", "test", "not", "neg", "mul", "imul", "div", "idiv",
};
static const char *const CONDITION_NAMES[16] = {
    "o", "no", "b", "ae", "z", "nz", "be", "a", "s", "ns", "pe", "po", "l", "ge", "le", "g",
};
static const char *const ADDRESS16_NAMES[8] = {
    "bx+si", "bx+di", "bp+si", "bp+di", "si", "di", "bp", "bx",
};
static const char *const SIZE_NAMES[3] = { "byte ", "word ", "dword " };

/* ------------------------------------------------------------------ text */

typedef struct {
    char *data;
    size_t capacity;
    size_t length;
} Text;

[[gnu::format(gnu_printf, 2, 3)]]
static void append(Text *text, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int written = vsnprintf(text->data + text->length, text->capacity - text->length, format,
                            arguments);
    va_end(arguments);
    if (written > 0) {
        text->length += (size_t)written;
        if (text->length >= text->capacity) {
            text->length = text->capacity - 1;
        }
    }
}

/* NASM's way of writing a number: 0..9 in decimal, larger values in hex. */
static void append_number(Text *text, uint64_t value) {
    if (value > 9) {
        append(text, "0x%llx", (unsigned long long)value);
    } else {
        append(text, "%llu", (unsigned long long)value);
    }
}

static void append_signed_number(Text *text, int64_t value) {
    if (value < 0) {
        append(text, "-");
        append_number(text, 0 - (uint64_t)value);
    } else {
        append_number(text, (uint64_t)value);
    }
}

/* A displacement after a register: "+0x10" or "-4". */
static void append_displacement(Text *text, int64_t value) {
    if (value >= 0) {
        append(text, "+");
    }
    append_signed_number(text, value);
}

/* ------------------------------------------------------------------ reading bytes */

typedef struct {
    const uint8_t *memory;
    uint16_t segment;
    uint32_t start;
    uint32_t ip;                /* not wrapped, so ip - start is the length */
    bool operand_32;
    bool address_32;
    const char *segment_override;   /* "es"..."gs", or nullptr */
} Decoder;

static uint8_t next8(Decoder *decoder) {
    uint8_t byte = decoder->memory[dos_cpu_linear(decoder->segment, decoder->ip)];
    decoder->ip += 1;
    return byte;
}

static uint16_t next16(Decoder *decoder) {
    uint8_t low = next8(decoder);
    return (uint16_t)(low | next8(decoder) << 8);
}

static uint32_t next32(Decoder *decoder) {
    uint32_t low = next16(decoder);
    return low | (uint32_t)next16(decoder) << 16;
}

static int8_t next_signed8(Decoder *decoder) {
    return (int8_t)next8(decoder);
}

/* An immediate of the operand size: 16 bits, or 32 with the 66h prefix. */
static uint32_t next_word_immediate(Decoder *decoder) {
    return decoder->operand_32 ? next32(decoder) : next16(decoder);
}

static int word_width(const Decoder *decoder) {
    return decoder->operand_32 ? 2 : 1;
}

/* Bit 0 of many opcodes picks a byte operand or a word (dword with 66h) one. */
static int width_from_opcode(const Decoder *decoder, uint8_t opcode) {
    return (opcode & 1) ? word_width(decoder) : 0;
}

static const char *word_register(const Decoder *decoder, int index) {
    return REGISTER_NAMES[word_width(decoder)][index];
}

/* A near jump target, within the segment. */
static void append_target(Text *text, uint32_t ip, uint32_t displacement) {
    append_number(text, (ip + displacement) & 0xFFFF);
}

/* ------------------------------------------------------------------ ModR/M */

typedef struct {
    uint8_t reg;
    uint8_t rm;
    bool is_memory;
    char memory[48];            /* "[ss:bp+di-2]" when is_memory */
} Operand;

static void append_scaled_index(Text *text, uint8_t index, uint8_t scale) {
    append(text, "%s", REGISTER_NAMES[2][index]);
    if (scale != 0) {
        append(text, "*%d", 1 << scale);
    }
}

/* The inside of a 32-bit memory operand (67h prefix): base+index*scale+displacement. */
static void append_address32(Decoder *decoder, Text *text, uint8_t mod, uint8_t rm) {
    if (rm == 4) {
        uint8_t sib = next8(decoder);
        uint8_t scale = sib >> 6;
        uint8_t index = (sib >> 3) & 7;
        uint8_t base = sib & 7;
        if (base == 5 && mod == 0) {
            uint32_t displacement = next32(decoder);
            if (index != 4) {
                append_scaled_index(text, index, scale);
                append(text, "+");
            }
            append_number(text, displacement);
            return;
        }
        append(text, "%s", REGISTER_NAMES[2][base]);
        if (index != 4) {
            append(text, "+");
            append_scaled_index(text, index, scale);
        }
    } else if (rm == 5 && mod == 0) {
        append_number(text, next32(decoder));
        return;
    } else {
        append(text, "%s", REGISTER_NAMES[2][rm]);
    }

    if (mod == 1) {
        append_displacement(text, next_signed8(decoder));
    } else if (mod == 2) {
        append_displacement(text, (int32_t)next32(decoder));
    }
}

static Operand decode_modrm(Decoder *decoder) {
    uint8_t modrm = next8(decoder);
    uint8_t mod = modrm >> 6;
    Operand operand = { .reg = (modrm >> 3) & 7, .rm = modrm & 7, .is_memory = mod != 3 };
    if (!operand.is_memory) {
        return operand;
    }

    Text text = { operand.memory, sizeof operand.memory, 0 };
    append(&text, "[");
    if (decoder->segment_override != nullptr) {
        append(&text, "%s:", decoder->segment_override);
    }
    if (decoder->address_32) {
        append_address32(decoder, &text, mod, operand.rm);
    } else if (mod == 0 && operand.rm == 6) {
        append_number(&text, next16(decoder));
    } else {
        append(&text, "%s", ADDRESS16_NAMES[operand.rm]);
        if (mod == 1) {
            append_displacement(&text, next_signed8(decoder));
        } else if (mod == 2) {
            append(&text, "+");
            append_number(&text, next16(decoder));
        }
    }
    append(&text, "]");
    return operand;
}

/* The r/m operand: a register of `width`, or the memory operand, with its size in front
   when `with_size` (needed when no register operand tells the size). */
static void append_rm(Text *text, const Operand *operand, int width, bool with_size) {
    if (!operand->is_memory) {
        append(text, "%s", REGISTER_NAMES[width][operand->rm]);
    } else if (with_size) {
        append(text, "%s%s", SIZE_NAMES[width], operand->memory);
    } else {
        append(text, "%s", operand->memory);
    }
}

/* ------------------------------------------------------------------ the 0Fh map */

static DosInstructionKind decode_0f(Decoder *decoder, Text *text) {
    uint8_t opcode = next8(decoder);
    int width = word_width(decoder);

    if (opcode >= 0x80 && opcode <= 0x8F) {
        uint32_t displacement = next_word_immediate(decoder);
        append(text, "j%s near ", CONDITION_NAMES[opcode & 15]);
        append_target(text, decoder->ip, displacement);
        return DOS_INSTRUCTION_JCC;
    }
    if (opcode >= 0x90 && opcode <= 0x9F) {
        Operand operand = decode_modrm(decoder);
        append(text, "set%s ", CONDITION_NAMES[opcode & 15]);
        append_rm(text, &operand, 0, true);
        return DOS_INSTRUCTION_PLAIN;
    }

    Operand operand;
    switch (opcode) {
    case 0xA0: append(text, "push fs"); break;
    case 0xA1: append(text, "pop fs"); break;
    case 0xA8: append(text, "push gs"); break;
    case 0xA9: append(text, "pop gs"); break;
    case 0xA3:
    case 0xAB:
    case 0xB3:
    case 0xBB: {
        static const char *const names[4] = { "bt", "bts", "btr", "btc" };
        operand = decode_modrm(decoder);
        append(text, "%s ", names[(opcode >> 3) & 3]);
        append_rm(text, &operand, width, false);
        append(text, ", %s", REGISTER_NAMES[width][operand.reg]);
        break;
    }
    case 0xBA: {
        static const char *const names[8] = { "?", "?", "?", "?", "bt", "bts", "btr", "btc" };
        operand = decode_modrm(decoder);
        append(text, "%s ", names[operand.reg]);
        append_rm(text, &operand, width, true);
        append(text, ", ");
        append_number(text, next8(decoder));
        break;
    }
    case 0xA4:
    case 0xA5:
    case 0xAC:
    case 0xAD:
        operand = decode_modrm(decoder);
        append(text, "%s ", opcode < 0xAC ? "shld" : "shrd");
        append_rm(text, &operand, width, false);
        append(text, ", %s, ", REGISTER_NAMES[width][operand.reg]);
        if (opcode == 0xA4 || opcode == 0xAC) {
            append_number(text, next8(decoder));
        } else {
            append(text, "cl");
        }
        break;
    case 0xAF:
        operand = decode_modrm(decoder);
        append(text, "imul %s, ", REGISTER_NAMES[width][operand.reg]);
        append_rm(text, &operand, width, false);
        break;
    case 0xB2:
    case 0xB4:
    case 0xB5:
        operand = decode_modrm(decoder);
        append(text, "%s %s, ", opcode == 0xB2 ? "lss" : opcode == 0xB4 ? "lfs" : "lgs",
               REGISTER_NAMES[width][operand.reg]);
        append_rm(text, &operand, width, false);
        break;
    case 0xB6:
    case 0xB7:
    case 0xBE:
    case 0xBF:
        operand = decode_modrm(decoder);
        append(text, "%s %s, ", opcode < 0xBE ? "movzx" : "movsx",
               REGISTER_NAMES[width][operand.reg]);
        append_rm(text, &operand, (opcode & 1) ? 1 : 0, true);
        break;
    case 0xBC:
    case 0xBD:
        operand = decode_modrm(decoder);
        append(text, "%s %s, ", opcode == 0xBC ? "bsf" : "bsr", REGISTER_NAMES[width][operand.reg]);
        append_rm(text, &operand, width, false);
        break;
    default:
        append(text, "(0x0f 0x%02x)", opcode);
        break;
    }
    return DOS_INSTRUCTION_PLAIN;
}

/* ------------------------------------------------------------------ one-byte opcodes */

/* The instructions without operands. Returns nullptr for any other opcode. */
static const char *operandless_name(uint8_t opcode, bool operand_32) {
    switch (opcode) {
    case 0x27: return "daa";
    case 0x2F: return "das";
    case 0x37: return "aaa";
    case 0x3F: return "aas";
    case 0x60: return operand_32 ? "pushad" : "pusha";
    case 0x61: return operand_32 ? "popad" : "popa";
    case 0x90: return "nop";
    case 0x98: return operand_32 ? "cwde" : "cbw";
    case 0x99: return operand_32 ? "cdq" : "cwd";
    case 0x9B: return "wait";
    case 0x9C: return operand_32 ? "pushfd" : "pushf";
    case 0x9D: return operand_32 ? "popfd" : "popf";
    case 0x9E: return "sahf";
    case 0x9F: return "lahf";
    case 0xC3: return "ret";
    case 0xC9: return "leave";
    case 0xCB: return "retf";
    case 0xCC: return "int3";
    case 0xCE: return "into";
    case 0xCF: return operand_32 ? "iretd" : "iret";
    case 0xD6: return "salc";
    case 0xD7: return "xlatb";
    case 0xF4: return "hlt";
    case 0xF5: return "cmc";
    case 0xF8: return "clc";
    case 0xF9: return "stc";
    case 0xFA: return "cli";
    case 0xFB: return "sti";
    case 0xFC: return "cld";
    case 0xFD: return "std";
    default: return nullptr;
    }
}

/* The string instructions, by opcode; nullptr for others. The "w" forms become "d" with 66h. */
static const char *string_name(uint8_t opcode) {
    switch (opcode) {
    case 0x6C: return "insb";
    case 0x6D: return "insw";
    case 0x6E: return "outsb";
    case 0x6F: return "outsw";
    case 0xA4: return "movsb";
    case 0xA5: return "movsw";
    case 0xA6: return "cmpsb";
    case 0xA7: return "cmpsw";
    case 0xAA: return "stosb";
    case 0xAB: return "stosw";
    case 0xAC: return "lodsb";
    case 0xAD: return "lodsw";
    case 0xAE: return "scasb";
    case 0xAF: return "scasw";
    default: return nullptr;
    }
}

static DosInstructionKind decode_string(Decoder *decoder, Text *text, uint8_t opcode,
                                        const char *repeat) {
    const char *name = string_name(opcode);
    size_t length = strlen(name);
    bool reads_source = opcode == 0x6E || opcode == 0x6F || (opcode >= 0xA4 && opcode <= 0xA7)
                        || opcode == 0xAC || opcode == 0xAD;
    append(text, "%s", repeat);
    if (decoder->segment_override != nullptr && reads_source) {
        append(text, "%s ", decoder->segment_override);
    }
    if (decoder->operand_32 && name[length - 1] == 'w') {
        append(text, "%.*sd", (int)(length - 1), name);
    } else {
        append(text, "%s", name);
    }
    return repeat[0] != '\0' ? DOS_INSTRUCTION_STRING : DOS_INSTRUCTION_PLAIN;
}

/* 00h-3Dh: the eight arithmetic operations in their six operand forms. */
static void decode_arithmetic(Decoder *decoder, Text *text, uint8_t opcode) {
    const char *name = ARITHMETIC_NAMES[opcode >> 3];
    uint8_t form = opcode & 7;
    if (form == 4) {
        append(text, "%s al, ", name);
        append_number(text, next8(decoder));
        return;
    }
    if (form == 5) {
        append(text, "%s %s, ", name, word_register(decoder, 0));
        append_number(text, next_word_immediate(decoder));
        return;
    }
    Operand operand = decode_modrm(decoder);
    int width = width_from_opcode(decoder, form);
    const char *reg = REGISTER_NAMES[width][operand.reg];
    if (form < 2) {
        append(text, "%s ", name);
        append_rm(text, &operand, width, false);
        append(text, ", %s", reg);
    } else {
        append(text, "%s %s, ", name, reg);
        append_rm(text, &operand, width, false);
    }
}

/* FFh: INC, DEC, CALL, JMP (near and far) and PUSH through r/m. */
static DosInstructionKind decode_word_group(Decoder *decoder, Text *text) {
    Operand operand = decode_modrm(decoder);
    int width = word_width(decoder);
    switch (operand.reg) {
    case 0:
    case 1:
        append(text, "%s ", operand.reg == 0 ? "inc" : "dec");
        append_rm(text, &operand, width, true);
        return DOS_INSTRUCTION_PLAIN;
    case 2:
    case 4:
        append(text, "%s ", operand.reg == 2 ? "call" : "jmp");
        append_rm(text, &operand, width, false);
        return operand.reg == 2 ? DOS_INSTRUCTION_CALL : DOS_INSTRUCTION_JMP;
    case 3:
    case 5:
        append(text, "%s far ", operand.reg == 3 ? "call" : "jmp");
        append_rm(text, &operand, width, false);
        return operand.reg == 3 ? DOS_INSTRUCTION_CALL : DOS_INSTRUCTION_JMP;
    case 6:
        append(text, "push ");
        append_rm(text, &operand, width, true);
        return DOS_INSTRUCTION_PLAIN;
    default:
        append(text, "(invalida)");
        return DOS_INSTRUCTION_PLAIN;
    }
}

/* F6h, F7h: TEST with an immediate, NOT, NEG, MUL, IMUL, DIV, IDIV. */
static void decode_unary_group(Decoder *decoder, Text *text, uint8_t opcode) {
    Operand operand = decode_modrm(decoder);
    int width = width_from_opcode(decoder, opcode);
    append(text, "%s ", UNARY_NAMES[operand.reg]);
    append_rm(text, &operand, width, true);
    if (operand.reg < 2) {
        append(text, ", ");
        append_number(text, width != 0 ? next_word_immediate(decoder) : next8(decoder));
    }
}

/* Moves and exchanges between r/m and a register (84h-8Bh, 8Ch-8Eh). */
static void decode_register_pair(Decoder *decoder, Text *text, uint8_t opcode) {
    Operand operand = decode_modrm(decoder);
    int width = width_from_opcode(decoder, opcode);
    const char *reg = REGISTER_NAMES[width][operand.reg];
    const char *name = opcode <= 0x85 ? "test" : opcode <= 0x87 ? "xchg" : "mov";
    if (opcode == 0x8A || opcode == 0x8B) {
        append(text, "%s %s, ", name, reg);
        append_rm(text, &operand, width, false);
    } else {
        append(text, "%s ", name);
        append_rm(text, &operand, width, false);
        append(text, ", %s", reg);
    }
}

static DosInstructionKind decode_body(Decoder *decoder, Text *text, uint8_t opcode,
                                      const char *repeat) {
    const char *name = operandless_name(opcode, decoder->operand_32);
    if (name != nullptr) {
        append(text, "%s", name);
        if (opcode == 0xC3 || opcode == 0xCB || opcode == 0xCF) {
            return DOS_INSTRUCTION_RET;
        }
        return opcode == 0xCC ? DOS_INSTRUCTION_INT : DOS_INSTRUCTION_PLAIN;
    }
    if (opcode < 0x40 && (opcode & 7) < 6) {
        decode_arithmetic(decoder, text, opcode);
        return DOS_INSTRUCTION_PLAIN;
    }
    if (opcode >= 0x40 && opcode < 0x60) {
        static const char *const names[4] = { "inc", "dec", "push", "pop" };
        append(text, "%s %s", names[(opcode - 0x40) >> 3], word_register(decoder, opcode & 7));
        return DOS_INSTRUCTION_PLAIN;
    }
    if (string_name(opcode) != nullptr) {
        return decode_string(decoder, text, opcode, repeat);
    }
    if (opcode >= 0x70 && opcode < 0x80) {
        int8_t displacement = next_signed8(decoder);
        append(text, "j%s ", CONDITION_NAMES[opcode & 15]);
        append_target(text, decoder->ip, (uint32_t)displacement);
        return DOS_INSTRUCTION_JCC;
    }
    if (opcode >= 0x91 && opcode <= 0x97) {
        append(text, "xchg %s, %s", word_register(decoder, 0), word_register(decoder, opcode & 7));
        return DOS_INSTRUCTION_PLAIN;
    }
    if (opcode >= 0xB0 && opcode <= 0xB7) {
        append(text, "mov %s, ", REGISTER_NAMES[0][opcode & 7]);
        append_number(text, next8(decoder));
        return DOS_INSTRUCTION_PLAIN;
    }
    if (opcode >= 0xB8 && opcode <= 0xBF) {
        append(text, "mov %s, ", word_register(decoder, opcode & 7));
        append_number(text, next_word_immediate(decoder));
        return DOS_INSTRUCTION_PLAIN;
    }
    if (opcode >= 0xD8 && opcode <= 0xDF) {
        Operand operand = decode_modrm(decoder);
        append(text, "esc %d, ", opcode - 0xD8);
        append_rm(text, &operand, 1, false);
        return DOS_INSTRUCTION_PLAIN;
    }
    if (opcode >= 0xE0 && opcode <= 0xE3) {
        static const char *const names[4] = { "loopne", "loope", "loop", "jcxz" };
        int8_t displacement = next_signed8(decoder);
        bool is_jecxz = opcode == 0xE3 && decoder->address_32;
        append(text, "%s ", is_jecxz ? "jecxz" : names[opcode - 0xE0]);
        append_target(text, decoder->ip, (uint32_t)displacement);
        return DOS_INSTRUCTION_LOOP;
    }

    Operand operand;
    const char *accumulator = (opcode & 1) ? word_register(decoder, 0) : "al";
    switch (opcode) {
    case 0x06: case 0x0E: case 0x16: case 0x1E:
        append(text, "push %s", SEGMENT_NAMES[opcode >> 3]);
        return DOS_INSTRUCTION_PLAIN;
    case 0x07: case 0x17: case 0x1F:
        append(text, "pop %s", SEGMENT_NAMES[opcode >> 3]);
        return DOS_INSTRUCTION_PLAIN;
    case 0x0F:
        return decode_0f(decoder, text);
    case 0x62:
        operand = decode_modrm(decoder);
        append(text, "bound %s, ", REGISTER_NAMES[1][operand.reg]);
        append_rm(text, &operand, 1, false);
        return DOS_INSTRUCTION_PLAIN;
    case 0x68:
        append(text, "push %s ", decoder->operand_32 ? "dword" : "word");
        append_number(text, next_word_immediate(decoder));
        return DOS_INSTRUCTION_PLAIN;
    case 0x6A:
        append(text, "push byte %d", next_signed8(decoder));
        return DOS_INSTRUCTION_PLAIN;
    case 0x69:
    case 0x6B: {
        operand = decode_modrm(decoder);
        int width = word_width(decoder);
        append(text, "imul %s, ", REGISTER_NAMES[width][operand.reg]);
        append_rm(text, &operand, width, false);
        if (opcode == 0x6B) {
            append(text, ", %d", next_signed8(decoder));
        } else {
            append(text, ", ");
            append_number(text, next_word_immediate(decoder));
        }
        return DOS_INSTRUCTION_PLAIN;
    }
    case 0x80: case 0x81: case 0x82: case 0x83:
        operand = decode_modrm(decoder);
        append(text, "%s ", ARITHMETIC_NAMES[operand.reg]);
        append_rm(text, &operand, width_from_opcode(decoder, opcode), true);
        append(text, ", ");
        if (opcode == 0x83) {
            append_signed_number(text, next_signed8(decoder));
        } else {
            append_number(text, opcode == 0x81 ? next_word_immediate(decoder) : next8(decoder));
        }
        return DOS_INSTRUCTION_PLAIN;
    case 0x84: case 0x85: case 0x86: case 0x87:
    case 0x88: case 0x89: case 0x8A: case 0x8B:
        decode_register_pair(decoder, text, opcode);
        return DOS_INSTRUCTION_PLAIN;
    case 0x8C:
        operand = decode_modrm(decoder);
        append(text, "mov ");
        append_rm(text, &operand, word_width(decoder), false);
        append(text, ", %s", SEGMENT_NAMES[operand.reg]);
        return DOS_INSTRUCTION_PLAIN;
    case 0x8D:
        operand = decode_modrm(decoder);
        append(text, "lea %s, ", word_register(decoder, operand.reg));
        append_rm(text, &operand, word_width(decoder), false);
        return DOS_INSTRUCTION_PLAIN;
    case 0x8E:
        operand = decode_modrm(decoder);
        append(text, "mov %s, ", SEGMENT_NAMES[operand.reg]);
        append_rm(text, &operand, 1, false);
        return DOS_INSTRUCTION_PLAIN;
    case 0x8F:
        operand = decode_modrm(decoder);
        append(text, "pop ");
        append_rm(text, &operand, word_width(decoder), true);
        return DOS_INSTRUCTION_PLAIN;
    case 0x9A:
    case 0xEA: {
        uint32_t offset = next_word_immediate(decoder);
        uint16_t segment = next16(decoder);
        append(text, "%s 0x%04x:0x%04x", opcode == 0x9A ? "call" : "jmp", segment, offset);
        return opcode == 0x9A ? DOS_INSTRUCTION_CALL : DOS_INSTRUCTION_JMP;
    }
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: {
        char memory[32];
        Text memory_text = { memory, sizeof memory, 0 };
        append(&memory_text, "[");
        if (decoder->segment_override != nullptr) {
            append(&memory_text, "%s:", decoder->segment_override);
        }
        append_number(&memory_text, decoder->address_32 ? next32(decoder) : next16(decoder));
        append(&memory_text, "]");
        if (opcode < 0xA2) {
            append(text, "mov %s, %s", accumulator, memory);
        } else {
            append(text, "mov %s, %s", memory, accumulator);
        }
        return DOS_INSTRUCTION_PLAIN;
    }
    case 0xA8:
    case 0xA9:
        append(text, "test %s, ", accumulator);
        append_number(text, opcode == 0xA8 ? next8(decoder) : next_word_immediate(decoder));
        return DOS_INSTRUCTION_PLAIN;
    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
        operand = decode_modrm(decoder);
        append(text, "%s ", SHIFT_NAMES[operand.reg]);
        append_rm(text, &operand, width_from_opcode(decoder, opcode), true);
        append(text, ", ");
        if (opcode == 0xC0 || opcode == 0xC1) {
            append_number(text, next8(decoder));
        } else {
            append(text, opcode <= 0xD1 ? "1" : "cl");
        }
        return DOS_INSTRUCTION_PLAIN;
    case 0xC2:
    case 0xCA:
        append(text, "%s ", opcode == 0xC2 ? "ret" : "retf");
        append_number(text, next16(decoder));
        return DOS_INSTRUCTION_RET;
    case 0xC4:
    case 0xC5:
        operand = decode_modrm(decoder);
        append(text, "%s %s, ", opcode == 0xC4 ? "les" : "lds",
               word_register(decoder, operand.reg));
        append_rm(text, &operand, word_width(decoder), false);
        return DOS_INSTRUCTION_PLAIN;
    case 0xC6:
    case 0xC7: {
        operand = decode_modrm(decoder);
        uint32_t immediate = (opcode & 1) ? next_word_immediate(decoder) : next8(decoder);
        append(text, "mov ");
        append_rm(text, &operand, width_from_opcode(decoder, opcode), true);
        append(text, ", ");
        append_number(text, immediate);
        return DOS_INSTRUCTION_PLAIN;
    }
    case 0xC8: {
        uint16_t frame_size = next16(decoder);
        append(text, "enter ");
        append_number(text, frame_size);
        append(text, ", %d", next8(decoder));
        return DOS_INSTRUCTION_PLAIN;
    }
    case 0xCD:
        append(text, "int 0x%02x", next8(decoder));
        return DOS_INSTRUCTION_INT;
    case 0xD4:
    case 0xD5: {
        uint8_t base = next8(decoder);
        append(text, "%s", opcode == 0xD4 ? "aam" : "aad");
        if (base != 10) {           /* 10 is the implied base and NASM omits it */
            append(text, " ");
            append_number(text, base);
        }
        return DOS_INSTRUCTION_PLAIN;
    }
    case 0xE4:
    case 0xE5:
        append(text, "in %s, ", accumulator);
        append_number(text, next8(decoder));
        return DOS_INSTRUCTION_PLAIN;
    case 0xE6:
    case 0xE7:
        append(text, "out ");
        append_number(text, next8(decoder));
        append(text, ", %s", accumulator);
        return DOS_INSTRUCTION_PLAIN;
    case 0xEC:
    case 0xED:
        append(text, "in %s, dx", accumulator);
        return DOS_INSTRUCTION_PLAIN;
    case 0xEE:
    case 0xEF:
        append(text, "out dx, %s", accumulator);
        return DOS_INSTRUCTION_PLAIN;
    case 0xE8:
    case 0xE9: {
        uint32_t displacement = next_word_immediate(decoder);
        append(text, "%s ", opcode == 0xE8 ? "call" : "jmp");
        append_target(text, decoder->ip, displacement);
        return opcode == 0xE8 ? DOS_INSTRUCTION_CALL : DOS_INSTRUCTION_JMP;
    }
    case 0xEB: {
        int8_t displacement = next_signed8(decoder);
        append(text, "jmp short ");
        append_target(text, decoder->ip, (uint32_t)displacement);
        return DOS_INSTRUCTION_JMP;
    }
    case 0xF6:
    case 0xF7:
        decode_unary_group(decoder, text, opcode);
        return DOS_INSTRUCTION_PLAIN;
    case 0xFE:
        operand = decode_modrm(decoder);
        if (operand.reg > 1) {
            append(text, "(invalida)");
        } else {
            append(text, "%s ", operand.reg == 0 ? "inc" : "dec");
            append_rm(text, &operand, 0, true);
        }
        return DOS_INSTRUCTION_PLAIN;
    case 0xFF:
        return decode_word_group(decoder, text);
    default:
        append(text, "db 0x%02x", opcode);
        return DOS_INSTRUCTION_PLAIN;
    }
}

/* ------------------------------------------------------------------ prefixes */

/* Applies one prefix byte to the decoder; false if `byte` is not a prefix. */
static bool apply_prefix(Decoder *decoder, uint8_t byte, const char **repeat, bool *has_lock) {
    switch (byte) {
    case 0x26: case 0x2E: case 0x36: case 0x3E:
        decoder->segment_override = SEGMENT_NAMES[(byte >> 3) & 3];
        return true;
    case 0x64: case 0x65:
        decoder->segment_override = SEGMENT_NAMES[byte - 0x60];
        return true;
    case 0x66: decoder->operand_32 = true; return true;
    case 0x67: decoder->address_32 = true; return true;
    case 0xF2: *repeat = "repne "; return true;
    case 0xF3: *repeat = "rep "; return true;
    case 0xF0: *has_lock = true; return true;
    default: return false;
    }
}

void dos_disasm_decode(const uint8_t *memory, uint16_t segment, uint16_t offset,
                       DosInstruction *instruction) {
    Decoder decoder = { .memory = memory, .segment = segment, .start = offset, .ip = offset };
    const char *repeat = "";
    bool has_lock = false;

    /* An instruction is at most 15 bytes: a longer run of prefixes stops there, and the last
       byte read is shown as data. */
    uint8_t opcode;
    do {
        opcode = next8(&decoder);
    } while (apply_prefix(&decoder, opcode, &repeat, &has_lock)
             && decoder.ip - decoder.start <= 14);

    char body[sizeof instruction->text];
    Text body_text = { body, sizeof body, 0 };
    instruction->kind = decode_body(&decoder, &body_text, opcode, repeat);
    instruction->length = (uint8_t)(decoder.ip - decoder.start);

    /* A REP in front of something that is not a string instruction does nothing, but the
       line shows the bytes as they are. */
    const char *shown_repeat = string_name(opcode) != nullptr ? "" : repeat;
    Text line = { instruction->text, sizeof instruction->text, 0 };
    append(&line, "%s%s", has_lock ? "lock " : "", shown_repeat);
    append(&line, "%s", body);
}

const char *dos_disasm_kind_name(DosInstructionKind kind) {
    switch (kind) {
    case DOS_INSTRUCTION_PLAIN: return "";
    case DOS_INSTRUCTION_CALL: return "call";
    case DOS_INSTRUCTION_INT: return "int";
    case DOS_INSTRUCTION_RET: return "ret";
    case DOS_INSTRUCTION_JMP: return "jmp";
    case DOS_INSTRUCTION_JCC: return "jcc";
    case DOS_INSTRUCTION_LOOP: return "loop";
    case DOS_INSTRUCTION_STRING: return "string";
    }
    return "";
}
