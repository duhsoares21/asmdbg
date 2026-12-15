/*
 * dos/font.c — reads glyphs out of a Windows .FON file.
 *
 * A .FON is a 16-bit Windows (NE) executable whose resources include one or more fonts of
 * type 8008h (RT_FONT). The NE header is found through the offset at 3Ch; its resource table
 * lists each resource with an offset in units of 1 << shift. A font resource starts with the
 * FNT header (Microsoft "Windows 3.1 font file format"): version at 0, width at 56h, height
 * at 58h, first and last character at 5Fh/60h, then a table of (width, offset) per character
 * at 76h (version 2.00) or 94h (3.00), with 2-byte or 4-byte offsets. Each glyph of an
 * 8-pixel-wide font is one byte per row.
 *
 * Every read is checked against the file size: a damaged file makes the load fail, it never
 * reads outside the buffer.
 */
#include "dos/font.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"

typedef struct {
    const uint8_t *data;
    size_t size;
} Bytes;

static bool read16(Bytes file, size_t at, uint32_t *value) {
    if (at + 2 > file.size) {
        return false;
    }
    *value = file.data[at] | (uint32_t)file.data[at + 1] << 8;
    return true;
}

static bool read32(Bytes file, size_t at, uint32_t *value) {
    uint32_t low;
    uint32_t high;
    if (!read16(file, at, &low) || !read16(file, at + 2, &high)) {
        return false;
    }
    *value = low | high << 16;
    return true;
}

/* The glyphs of one font resource, if it is 8 pixels wide and `height` rows high. Characters
   the font lacks (or with another width) stay absent. Returns false if the resource is not
   such a font or is damaged. */
static bool read_font_resource(Bytes file, size_t font, int height, uint8_t *glyphs,
                               bool present[256]) {
    uint32_t version;
    uint32_t font_width;
    uint32_t font_height;
    if (!read16(file, font, &version) || !read16(file, font + 0x56, &font_width)
        || !read16(file, font + 0x58, &font_height) || font + 0x61 > file.size) {
        return false;
    }
    if (font_height != (uint32_t)height || (font_width != 0 && font_width != 8)) {
        return false;
    }

    uint8_t first = file.data[font + 0x5F];
    uint8_t last = file.data[font + 0x60];
    bool is_version_2 = version == 0x200;
    size_t table = font + (is_version_2 ? 0x76 : 0x94);
    for (int c = first; c <= last; c++) {
        uint32_t width;
        uint32_t offset;
        size_t entry = table + (size_t)(c - first) * (is_version_2 ? 4 : 6);
        bool ok = read16(file, entry, &width)
                  && (is_version_2 ? read16(file, entry + 2, &offset)
                                   : read32(file, entry + 2, &offset));
        if (!ok) {
            return false;
        }
        if (width != 8) {
            continue;
        }
        /* A glyph cut short by the end of the file keeps the rows that are there. */
        size_t start = font + offset;
        for (int row = 0; row < height && start + row < file.size; row++) {
            glyphs[c * height + row] = file.data[start + row];
        }
        present[c] = true;
    }
    return true;
}

/* Finds the first 8-pixel font of `height` rows in the Windows font `file_name`. */
static bool read_fon(const char *file_name, int height, uint8_t *glyphs, bool present[256]) {
    const char *windows = getenv("WINDIR");
    Arena arena;
    arena_init(&arena, 64 * 1024);
    Str path = str_format(&arena, "%s\\Fonts\\%s", windows != nullptr ? windows : "C:\\Windows",
                          file_name);
    Str text;
    Error error;
    bool found = false;
    if (file_read_all(&arena, path, &text, &error)) {
        Bytes file = { (const uint8_t *)text.data, text.length };
        uint32_t ne;
        uint32_t table_offset;
        uint32_t shift;
        if (read32(file, 0x3C, &ne) && ne + 2 <= file.size && memcmp(file.data + ne, "NE", 2) == 0
            && read16(file, ne + 0x24, &table_offset) && read16(file, ne + table_offset, &shift)
            && shift < 16) {
            size_t entry = ne + table_offset + 2;
            uint32_t type;
            uint32_t count;
            while (!found && read16(file, entry, &type) && type != 0
                   && read16(file, entry + 2, &count)) {
                entry += 8;
                for (uint32_t i = 0; i < count && !found; i++, entry += 12) {
                    uint32_t offset;
                    if (type == 0x8008 && read16(file, entry, &offset)) {
                        found = read_font_resource(file, (size_t)offset << shift, height, glyphs,
                                                   present);
                    }
                }
            }
        }
    }
    arena_free(&arena);
    return found;
}

/* A font is usable only if it has the capital letters; some .FON files carry other sizes
   or symbol sets under the same height. */
static bool has_capital_letters(const bool present[256]) {
    for (int c = 'A'; c <= 'Z'; c++) {
        if (present[c]) {
            return true;
        }
    }
    return false;
}

bool dos_font_load_8x8(uint8_t glyphs[DOS_FONT_8X8_SIZE]) {
    bool present[256] = { false };
    memset(glyphs, 0, DOS_FONT_8X8_SIZE);
    return read_fon("cga80woa.fon", 8, glyphs, present) && has_capital_letters(present);
}

bool dos_font_load_8x16(uint8_t glyphs[DOS_FONT_8X16_SIZE]) {
    uint8_t rows12[256 * 12] = { 0 };
    bool present[256] = { false };
    if (!read_fon("vgaoem.fon", 12, rows12, present)
        || memchr(present, true, sizeof present) == nullptr) {
        return false;
    }

    /* Two rows above and two below; box and block characters extend their edge rows. */
    memset(glyphs, 0, DOS_FONT_8X16_SIZE);
    for (int c = 0; c < 256; c++) {
        if (!present[c]) {
            continue;
        }
        const uint8_t *rows = rows12 + c * 12;
        uint8_t *cell = glyphs + c * 16;
        memcpy(cell + 2, rows, 12);
        if (c >= 0xB0 && c <= 0xDF) {
            cell[0] = cell[1] = rows[0];
            cell[14] = cell[15] = rows[11];
        }
    }
    return true;
}
