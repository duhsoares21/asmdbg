/*
 * dos/mz.h — the header of a DOS .EXE program (the "MZ" format).
 *
 * The file starts with a 1Ch-byte header of 16-bit fields, followed by the relocation table
 * and padding up to `header_paragraphs` * 16; the load image follows. Each relocation names
 * a word of the image (segment:offset, relative to the image start) to which DOS adds the
 * segment where the image was loaded.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

typedef struct {
    uint16_t last_page_bytes;       /* bytes used in the last 512-byte page; 0 = all of it */
    uint16_t pages;                 /* 512-byte pages in the file, header included */
    uint16_t relocation_count;
    uint16_t header_paragraphs;
    uint16_t min_alloc;             /* paragraphs needed after the image (BSS, stack) */
    uint16_t max_alloc;             /* paragraphs wanted; FFFFh = all free memory */
    uint16_t ss;                    /* relative to the load segment */
    uint16_t sp;
    uint16_t checksum;
    uint16_t ip;
    uint16_t cs;                    /* relative to the load segment */
    uint16_t relocation_offset;     /* file offset of the relocation table */
    size_t size;                    /* bytes of the file that belong to the program */
} DosMzHeader;

/* Reads the header, and checks that the relocation table lies inside the file. The error
   messages are the ones the user sees. */
[[nodiscard]] bool dos_mz_parse(const uint8_t *data, size_t length, DosMzHeader *header,
                                Error *error);

/* Relocation `index` (below header->relocation_count) of a parsed file. */
void dos_mz_relocation(const uint8_t *data, const DosMzHeader *header, int index,
                       uint16_t *segment, uint16_t *offset);

typedef struct {
    uint32_t segment;               /* relative to the image start */
    uint32_t offset;
} DosMzRelocation;

/* An MZ file around `image`: the header, the relocation table padded to a paragraph, then
   the image. `bss` bytes after the image become the minimum allocation; the maximum is
   all free memory. Fields are 16 bits wide in the format: larger values are cut. */
Str dos_mz_build(Arena *arena, const uint8_t *image, size_t image_size,
                 const DosMzRelocation *relocations, size_t relocation_count, uint64_t bss,
                 uint32_t entry_cs, uint32_t entry_ip, uint32_t stack_ss, uint32_t stack_sp);

/* A summary of an MZ file, for `asmdbg link --info` (Portuguese, one fact per line). */
[[nodiscard]] bool dos_mz_describe(Arena *arena, const uint8_t *data, size_t length, Str *text,
                                   Error *error);
