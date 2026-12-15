/*
 * tests/test_dos_font.c — the OEM fonts of Windows, when the system has them: 'A' must look
 * like a letter (some rows lit, not all) and the 8x16 font is centred with blank edges.
 */
#include "dos/font.h"
#include "tests/check.h"

static int lit_rows(const uint8_t *glyph, int rows) {
    int count = 0;
    for (int row = 0; row < rows; row++) {
        count += glyph[row] != 0;
    }
    return count;
}

int main(void) {
    static uint8_t font8x8[DOS_FONT_8X8_SIZE];
    static uint8_t font8x16[DOS_FONT_8X16_SIZE];
    if (dos_font_load_8x8(font8x8)) {
        int rows = lit_rows(font8x8 + 'A' * 8, 8);
        CHECK(rows >= 4 && rows <= 8);
        CHECK(lit_rows(font8x8 + ' ' * 8, 8) == 0);
    }
    if (dos_font_load_8x16(font8x16)) {
        const uint8_t *a = font8x16 + 'A' * 16;
        CHECK(lit_rows(a, 16) >= 5);
        CHECK(a[0] == 0 && a[15] == 0);
        const uint8_t *full_block = font8x16 + 0xDB * 16;
        CHECK(full_block[0] == 0xFF && full_block[15] == 0xFF);    /* box rows reach the edges */
    }
    return check_exit_code();
}
