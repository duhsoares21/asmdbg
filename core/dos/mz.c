/*
 * dos/mz.c — reading the MZ header.
 */
#include "dos/mz.h"

#include <string.h>

static uint16_t read16(const uint8_t *data, size_t at) {
    return (uint16_t)(data[at] | data[at + 1] << 8);
}

bool dos_mz_parse(const uint8_t *data, size_t length, DosMzHeader *header, Error *error) {
    bool has_signature = length >= 0x1C && ((data[0] == 'M' && data[1] == 'Z')
                                            || (data[0] == 'Z' && data[1] == 'M'));
    if (!has_signature) {
        error_set(error, "nao e um programa .EXE (cabecalho MZ ausente)");
        return false;
    }

    *header = (DosMzHeader){
        .last_page_bytes = read16(data, 0x02),
        .pages = read16(data, 0x04),
        .relocation_count = read16(data, 0x06),
        .header_paragraphs = read16(data, 0x08),
        .min_alloc = read16(data, 0x0A),
        .max_alloc = read16(data, 0x0C),
        .ss = read16(data, 0x0E),
        .sp = read16(data, 0x10),
        .checksum = read16(data, 0x12),
        .ip = read16(data, 0x14),
        .cs = read16(data, 0x16),
        .relocation_offset = read16(data, 0x18),
    };

    /* The last page counts only its used bytes; the file may also be cut short. */
    size_t size = (size_t)header->pages * 512;
    if (header->last_page_bytes != 0) {
        size = size >= 512u - header->last_page_bytes ? size - (512u - header->last_page_bytes)
                                                       : 0;
    }
    header->size = size < length ? size : length;

    size_t table_end = header->relocation_offset + 4 * (size_t)header->relocation_count;
    if (table_end > length) {
        error_set(error, "cabecalho MZ invalido: a tabela de relocacoes passa do fim do arquivo");
        return false;
    }
    return true;
}

void dos_mz_relocation(const uint8_t *data, const DosMzHeader *header, int index,
                       uint16_t *segment, uint16_t *offset) {
    size_t at = header->relocation_offset + 4 * (size_t)index;
    *offset = read16(data, at);
    *segment = read16(data, at + 2);
}

static void write16(uint8_t *data, size_t at, uint32_t value) {
    data[at] = (uint8_t)value;
    data[at + 1] = (uint8_t)(value >> 8);
}

Str dos_mz_build(Arena *arena, const uint8_t *image, size_t image_size,
                 const DosMzRelocation *relocations, size_t relocation_count, uint64_t bss,
                 uint32_t entry_cs, uint32_t entry_ip, uint32_t stack_ss, uint32_t stack_sp) {
    size_t header_paragraphs = (0x1C + 4 * relocation_count + 15) / 16;
    size_t header_size = header_paragraphs * 16;
    size_t total = header_size + image_size;
    uint8_t *file = arena_alloc(arena, total);
    memset(file, 0, header_size);
    memcpy(file, "MZ", 2);
    write16(file, 0x02, (uint32_t)(total % 512));
    write16(file, 0x04, (uint32_t)((total + 511) / 512));
    write16(file, 0x06, (uint32_t)relocation_count);
    write16(file, 0x08, (uint32_t)header_paragraphs);
    write16(file, 0x0A, (uint32_t)((bss + 15) / 16));
    write16(file, 0x0C, 0xFFFF);
    write16(file, 0x0E, stack_ss);
    write16(file, 0x10, stack_sp);
    write16(file, 0x14, entry_ip);
    write16(file, 0x16, entry_cs);
    write16(file, 0x18, 0x1C);
    for (size_t i = 0; i < relocation_count; i++) {
        write16(file, 0x1C + 4 * i, relocations[i].offset);
        write16(file, 0x1C + 4 * i + 2, relocations[i].segment);
    }
    memcpy(file + header_size, image, image_size);
    return (Str){ (const char *)file, total };
}

bool dos_mz_describe(Arena *arena, const uint8_t *data, size_t length, Str *text,
                     Error *error) {
    DosMzHeader header;
    if (!dos_mz_parse(data, length, &header, error)) {
        return false;
    }
    long long header_size = (long long)header.header_paragraphs * 16;
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append_format(&out,
                              "programa MZ: %zu bytes; cabecalho %lld bytes; imagem %lld bytes\n",
                              length, header_size, (long long)header.size - header_size);
    str_builder_append_format(&out, "entrada CS:IP = %04X:%04X (relativo ao segmento de carga)\n",
                              header.cs, header.ip);
    str_builder_append_format(&out, "pilha SS:SP = %04X:%04X\n", header.ss, header.sp);
    str_builder_append_format(&out, "memoria extra: minima %d bytes, maxima ",
                              header.min_alloc * 16);
    if (header.max_alloc == 0xFFFF) {
        str_builder_append(&out, STR_LIT("toda a livre\n"));
    } else {
        str_builder_append_format(&out, "%d bytes\n", header.max_alloc * 16);
    }
    str_builder_append_format(&out, "relocacoes: %d", header.relocation_count);
    for (int i = 0; i < header.relocation_count; i++) {
        uint16_t segment;
        uint16_t offset;
        dos_mz_relocation(data, &header, i, &segment, &offset);
        str_builder_append_format(&out, "\n  %04X:%04X", segment, offset);
    }
    *text = str_builder_result(&out);
    return true;
}
