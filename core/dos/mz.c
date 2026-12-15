/*
 * dos/mz.c — reading the MZ header.
 */
#include "dos/mz.h"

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
