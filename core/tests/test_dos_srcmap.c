/*
 * tests/test_dos_srcmap.c — reading the NASM map of a .COM. The listing and the search by
 * address are in test_nasm_srcmap.c; tests/test_core_dos_srcmap.py compares the whole map
 * with the Python one.
 */
#include "dos/srcmap.h"
#include "tests/check.h"

static void test_nasm_map(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    Str text = STR_LIT("-- Sections (summary) --\n"
                       "Vstart    Start     Stop      Length    Class     Name\n"
                       "      100          0         20  00000020  progbits  .text\n"
                       "      120         20         30  00000010  nobits    .bss\n"
                       "-- Symbols ------\n"
                       "---- Section .text ----\n"
                       "Real              Virtual           Name\n"
                       "             0               100    inicio\n"
                       "             4               104    inicio.volta\n"
                       "             9               109    dois nomes\n");
    DosNasmMap map = dos_srcmap_parse_map(&arena, text);
    CHECK(map.sections.entries.count == 2 && map.symbols.entries.count == 2);
    const NasmNamedAddress *bss = vec_at(&map.sections.entries, 1);
    CHECK_STR(bss->name, STR_LIT(".bss"));
    CHECK(bss->value == 0x120);
    const NasmNamedAddress *volta = vec_at(&map.symbols.entries, 1);
    CHECK_STR(volta->name, STR_LIT("inicio.volta"));
    CHECK(volta->value == 0x104);
    arena_free(&arena);
}

int main(void) {
    test_nasm_map();
    return check_exit_code();
}
