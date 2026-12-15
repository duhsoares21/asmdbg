/*
 * tests/test_dos_srcmap.c — reading NASM listings and maps, and the address <-> line search.
 * tests/test_core_dos_srcmap.py compares the whole map with the Python one.
 */
#include "dos/srcmap.h"
#include "tests/check.h"

static void test_listing(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    Str text = STR_LIT("     1                                  org 100h\r\n"
                       "     2 00000000 B409                    mov ah, 09h\n"
                       "     3 00000002 BA[0C00]                mov dx, msg\n"
                       "     4 00000005 6F6C61206D756E646F-     msg: db 'ola mundo e mais'\n"
                       "     4 0000000E 206520 \n"
                       "     5 00000011 <res 10h>               resb 16\n"
                       "     6 00000021 ????                    resw 1\n");
    Vec lines = dos_srcmap_parse_listing(&arena, text);
    CHECK(lines.count == 4);
    const DosListingLine *items = lines.items;
    CHECK(items[0].line == 2 && items[0].offset == 0 && items[0].size == 2);
    CHECK(items[1].line == 3 && items[1].offset == 2 && items[1].size == 3);
    CHECK(items[2].line == 4 && items[2].offset == 5 && items[2].size == 12);  /* 9 + 3 */
    /* Line 5 is skipped: "<res" is not data. */
    CHECK(items[3].line == 6 && items[3].offset == 0x21 && items[3].size == 0);   /* unknown */
    arena_free(&arena);
}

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
    CHECK(map.sections.count == 2 && map.symbols.count == 2);
    const DosMapEntry *bss = vec_at(&map.sections, 1);
    CHECK_STR(bss->name, STR_LIT(".bss"));
    CHECK(bss->value == 0x120);
    const DosMapEntry *volta = vec_at(&map.symbols, 1);
    CHECK_STR(volta->name, STR_LIT("inicio.volta"));
    CHECK(volta->value == 0x104);
    arena_free(&arena);
}

static void add_line(DosSourceMap *map, uint64_t offset, uint64_t size, int line) {
    DosSourceLine source = {
        .section = STR_LIT(".text"),
        .offset = offset,
        .size = size,
        .file = STR_LIT("C:\\prog\\main.asm"),
        .line = line,
        .text = STR_LIT("nop"),
    };
    dos_srcmap_add_line(map, &source);
}

static void test_search(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    DosSourceMap map;
    dos_srcmap_init(&map, &arena);
    add_line(&map, 4, 3, 12);
    add_line(&map, 0, 2, 10);
    add_line(&map, 2, 2, 12);                   /* a macro line with two instructions */
    dos_srcmap_reindex(&map);
    CHECK(map.sorted_count == 0);               /* no base yet */
    dos_srcmap_set_base(&map, 0, STR_LIT(".text"), 0x8100);
    dos_srcmap_set_symbol(&map, STR_LIT("inicio"), 0x8100);
    dos_srcmap_set_symbol(&map, STR_LIT("..start"), 0x8102);
    dos_srcmap_set_symbol(&map, STR_LIT("meio"), 0x8104);
    dos_srcmap_set_symbol_default(&map, STR_LIT("meio"), 0x9999);
    dos_srcmap_reindex(&map);

    CHECK(dos_srcmap_lookup(&map, 0x80FF) == nullptr);
    CHECK(dos_srcmap_lookup(&map, 0x8101)->line == 10);
    CHECK(dos_srcmap_lookup(&map, 0x8106)->offset == 4);
    CHECK(dos_srcmap_lookup(&map, 0x8107) == nullptr);

    Vec addresses = dos_srcmap_addresses_for(&arena, &map, STR_LIT("c:/PROG/main.asm"), 12);
    CHECK(addresses.count == 2);
    CHECK(*(uint64_t *)vec_at(&addresses, 0) == 0x8102);
    CHECK(*(uint64_t *)vec_at(&addresses, 1) == 0x8104);
    Vec lines = dos_srcmap_lines_of(&arena, &map, STR_LIT("C:\\prog\\main.asm"));
    CHECK(lines.count == 2 && ((DosLineAddresses *)vec_at(&lines, 0))->line == 12);

    uint64_t address;
    CHECK(dos_srcmap_symbol_address(&map, STR_LIT("meio"), &address) && address == 0x8104);
    CHECK(!dos_srcmap_symbol_address(&map, STR_LIT("outro"), &address));
    CHECK_STR(dos_srcmap_symbol_at(&map, 0x8103), STR_LIT("inicio"));   /* ..start skipped */
    CHECK_STR(dos_srcmap_symbol_at(&map, 0x9000), STR_LIT("meio"));
    CHECK_STR(dos_srcmap_symbol_at(&map, 0x80FF), STR_LIT(""));
    CHECK(dos_srcmap_first_address_in(&map, 0x8101, 0x9000, &address) && address == 0x8102);
    CHECK(!dos_srcmap_first_address_in(&map, 0x8105, 0x9000, &address));
    arena_free(&arena);
}

int main(void) {
    test_listing();
    test_nasm_map();
    test_search();
    return check_exit_code();
}
