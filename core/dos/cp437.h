/*
 * dos/cp437.h — code page 437, the character set of DOS and of the PC's text screen.
 *
 * Bytes 00h-7Fh are ASCII (control characters included, as the console treats them, not the
 * smiley glyphs the screen draws for them); 80h-FFh are accented letters, Greek letters and
 * the box-drawing set. Program output and screen text reach the UI as UTF-8, and text the
 * user types reaches the program as CP437, with '?' for characters CP437 does not have.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"

uint32_t dos_cp437_to_unicode(uint8_t byte);

/* The CP437 byte for a Unicode code point, or '?' if there is none. */
uint8_t dos_cp437_from_unicode(uint32_t code_point);

/* Whether the character is white space (what trimming the end of a screen line removes):
   TAB, LF, VT, FF, CR, the four separators 1Ch-1Fh, space and the no-break space FFh. */
bool dos_cp437_is_space(uint8_t byte);

void dos_cp437_append_utf8(StrBuilder *builder, uint8_t byte);

/* The character in UTF-8 (every CP437 character takes at most 3 bytes); returns the length. */
int dos_cp437_to_utf8(uint8_t byte, char utf8[3]);

/* CP437 `bytes` as UTF-8 text (Python's bytes.decode("cp437")): DOS-era documents. */
Str dos_cp437_decode(Arena *arena, Str bytes);

/* `text` (UTF-8) in CP437. Invalid UTF-8 becomes '?' too. */
Str dos_cp437_from_utf8(Arena *arena, Str text);
