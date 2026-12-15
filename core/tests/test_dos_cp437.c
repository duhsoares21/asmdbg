/*
 * tests/test_dos_cp437.c — the code page 437 table and conversions.
 */
#include "dos/cp437.h"
#include "tests/check.h"

static void test_table(void) {
    CHECK(dos_cp437_to_unicode('A') == 'A');
    CHECK(dos_cp437_to_unicode(0x0A) == 0x0A);          /* control characters stay ASCII */
    CHECK(dos_cp437_to_unicode(0x82) == 0x00E9);        /* e acute */
    CHECK(dos_cp437_to_unicode(0xC9) == 0x2554);        /* box corner */
    CHECK(dos_cp437_to_unicode(0xFF) == 0x00A0);
    CHECK(dos_cp437_from_unicode(0x2554) == 0xC9);
    CHECK(dos_cp437_from_unicode(0x20AC) == '?');       /* the euro sign is not in CP437 */
    CHECK(dos_cp437_is_space(' ') && dos_cp437_is_space(0xFF) && dos_cp437_is_space(0x1F));
    CHECK(!dos_cp437_is_space(0x08) && !dos_cp437_is_space(0xB0));
}

static void test_utf8_both_ways(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Str bytes = dos_cp437_from_utf8(&arena, STR_LIT("a\xC3\xA9\xE2\x95\x94\xE2\x82\xAC\xFF"));
    CHECK_STR(bytes, STR_LIT("a\x82\xC9??"));           /* the euro and a bad byte become '?' */

    char utf8[3];
    CHECK(dos_cp437_to_utf8(0xC9, utf8) == 3);
    CHECK_STR(((Str){ utf8, 3 }), STR_LIT("\xE2\x95\x94"));
    CHECK(dos_cp437_to_utf8(0x82, utf8) == 2 && dos_cp437_to_utf8('x', utf8) == 1);
    arena_free(&arena);
}

int main(void) {
    test_table();
    test_utf8_both_ways();
    return check_exit_code();
}
