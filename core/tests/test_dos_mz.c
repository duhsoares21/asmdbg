/*
 * tests/test_dos_mz.c — reading MZ headers, good and damaged.
 */
#include <string.h>

#include "dos/mz.h"
#include "tests/check.h"

static void put16(uint8_t *data, size_t at, uint16_t value) {
    data[at] = (uint8_t)value;
    data[at + 1] = (uint8_t)(value >> 8);
}

static void test_header_and_relocations(void) {
    uint8_t file[600] = { 0 };
    memcpy(file, "MZ", 2);
    put16(file, 0x02, 600 - 512);       /* last page: 88 bytes */
    put16(file, 0x04, 2);
    put16(file, 0x06, 2);               /* two relocations */
    put16(file, 0x08, 2);
    put16(file, 0x0A, 0x10);
    put16(file, 0x0E, 0x30);
    put16(file, 0x10, 0x200);
    put16(file, 0x14, 0x12);
    put16(file, 0x16, 0x01);
    put16(file, 0x18, 0x1C);
    put16(file, 0x1C, 0x0004);          /* 0000:0004 */
    put16(file, 0x1E, 0x0000);
    put16(file, 0x20, 0x0002);          /* 0001:0002 */
    put16(file, 0x22, 0x0001);

    DosMzHeader header;
    Error error;
    CHECK(dos_mz_parse(file, sizeof file, &header, &error));
    CHECK(header.size == 600 && header.header_paragraphs == 2 && header.min_alloc == 0x10);
    CHECK(header.ss == 0x30 && header.sp == 0x200 && header.cs == 1 && header.ip == 0x12);
    uint16_t segment;
    uint16_t offset;
    dos_mz_relocation(file, &header, 1, &segment, &offset);
    CHECK(segment == 1 && offset == 2);

    /* A file shorter than its header says: the program is what is there. */
    CHECK(dos_mz_parse(file, 550, &header, &error) && header.size == 550);
}

static void test_damaged_files(void) {
    uint8_t file[64] = { 0 };
    DosMzHeader header;
    Error error;
    CHECK(!dos_mz_parse(file, sizeof file, &header, &error));
    CHECK_STR(str_from_cstr(error.message),
              STR_LIT("nao e um programa .EXE (cabecalho MZ ausente)"));

    memcpy(file, "ZM", 2);
    put16(file, 0x06, 100);             /* 100 relocations in a 64-byte file */
    put16(file, 0x18, 0x1C);
    CHECK(!dos_mz_parse(file, sizeof file, &header, &error));
}

int main(void) {
    test_header_and_relocations();
    test_damaged_files();
    return check_exit_code();
}
