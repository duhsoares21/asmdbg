/*
 * dos/font.h — the code page 437 bitmap fonts of the emulated VGA ROM and the DOS screen.
 *
 * asmdbg ships no glyphs of its own: it reads the OEM bitmap fonts that come with Windows
 * (%WINDIR%\Fonts), stored as .FON files (NE executables holding FNT 2.0/3.0 resources):
 *
 * - 8x8: cga80woa.fon, the CGA font for 80 columns;
 * - 8x16: vgaoem.fon, the 8x12 font of the OEM console, centred in 16 rows as on a VGA. The
 *   box-drawing and block characters (B0h-DFh) repeat their first and last row, so they still
 *   join from one 16-row cell to the next.
 *
 * Without the fonts (another system, a different folder) the functions return false: INT 10h
 * then draws no text in mode 13h, and the DOS screen of the UI uses its own font.
 */
#pragma once

#include <stdint.h>

constexpr int DOS_FONT_8X8_SIZE = 256 * 8;
constexpr int DOS_FONT_8X16_SIZE = 256 * 16;

/* 256 glyphs of 8 rows, one byte per row (bit 7 is the leftmost pixel). */
[[nodiscard]] bool dos_font_load_8x8(uint8_t glyphs[DOS_FONT_8X8_SIZE]);

/* 256 glyphs of 16 rows. */
[[nodiscard]] bool dos_font_load_8x16(uint8_t glyphs[DOS_FONT_8X16_SIZE]);
