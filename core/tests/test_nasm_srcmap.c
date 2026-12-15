/*
 * tests/test_nasm_srcmap.c — reading NASM listings (offsets, sizes and bytes), the search
 * between addresses and lines, and checking a map against the program's memory.
 */
#include <string.h>

#include "nasm/listing.h"
#include "nasm/srcmap.h"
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
    Vec lines = nasm_listing_parse(&arena, text);
    CHECK(lines.count == 4);
    const NasmListingLine *items = lines.items;
    CHECK(items[0].line == 2 && items[0].offset == 0 && items[0].size == 2);
    CHECK(items[1].line == 3 && items[1].offset == 2 && items[1].size == 3);
    CHECK(items[2].line == 4 && items[2].offset == 5 && items[2].size == 12);  /* 9 + 3 */
    /* Line 5 is skipped: "<res" is not data. */
    CHECK(items[3].line == 6 && items[3].offset == 0x21 && items[3].size == 0);   /* unknown */
    arena_free(&arena);
}

static void test_listing_bytes(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    Str text = STR_LIT("     5 00000000 4883EC28                sub rsp, 40\n"
                       "     6 00000004 E8(00000000)            call Render\n"
                       "     7 00000009 8B0D[00000000]          mov ecx, [current]\n"
                       "     8 0000000F 48B8EFCDAB8967452301-   mov rax, 0x0123456789abcdef\n"
                       "     8 00000019 00                  \n"
                       "     9 0000001A <rep 3h>                times 3 nop\n");
    Vec lines = nasm_listing_parse(&arena, text);
    CHECK(lines.count == 4);
    const NasmListingLine *items = lines.items;
    CHECK(items[0].code != nullptr && items[0].code[0] == 0x48 && items[0].code[3] == 0x28);
    CHECK(items[1].size == 5 && items[1].code[0] == 0xE8 && items[1].code[1] == -1
          && items[1].code[4] == -1);
    CHECK(items[2].size == 6 && items[2].code[1] == 0x0D && items[2].code[2] == -1);
    CHECK(items[3].size == 11 && items[3].code[9] == 0x01 && items[3].code[10] == 0x00);
    arena_free(&arena);
}

static void add_line(NasmSourceMap *map, uint64_t offset, uint64_t size, int line) {
    NasmSourceLine source = {
        .section = STR_LIT(".text"),
        .offset = offset,
        .size = size,
        .file = STR_LIT("C:\\prog\\main.asm"),
        .line = line,
        .text = STR_LIT("nop"),
    };
    nasm_srcmap_add_line(map, &source);
}

static void test_search(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    NasmSourceMap map;
    nasm_srcmap_init(&map, &arena);
    add_line(&map, 4, 3, 12);
    add_line(&map, 0, 2, 10);
    add_line(&map, 2, 2, 12);                   /* a macro line with two instructions */
    nasm_srcmap_reindex(&map);
    CHECK(map.sorted_count == 0);               /* no base yet */
    nasm_srcmap_set_base(&map, 0, STR_LIT(".text"), 0x8100);
    nasm_srcmap_set_symbol(&map, STR_LIT("inicio"), 0x8100);
    nasm_srcmap_set_symbol(&map, STR_LIT("..start"), 0x8102);
    nasm_srcmap_set_symbol(&map, STR_LIT("meio"), 0x8104);
    nasm_srcmap_set_symbol_default(&map, STR_LIT("meio"), 0x9999);
    nasm_srcmap_reindex(&map);

    CHECK(nasm_srcmap_lookup(&map, 0x80FF) == nullptr);
    CHECK(nasm_srcmap_lookup(&map, 0x8101)->line == 10);
    CHECK(nasm_srcmap_lookup(&map, 0x8106)->offset == 4);
    CHECK(nasm_srcmap_lookup(&map, 0x8107) == nullptr);

    Vec addresses = nasm_srcmap_addresses_for(&arena, &map, STR_LIT("c:/PROG/main.asm"), 12);
    CHECK(addresses.count == 2);
    CHECK(*(uint64_t *)vec_at(&addresses, 0) == 0x8102);
    CHECK(*(uint64_t *)vec_at(&addresses, 1) == 0x8104);
    Vec lines = nasm_srcmap_lines_of(&arena, &map, STR_LIT("C:\\prog\\main.asm"));
    CHECK(lines.count == 2 && ((NasmLineAddresses *)vec_at(&lines, 0))->line == 12);

    uint64_t address;
    CHECK(nasm_srcmap_symbol_address(&map, STR_LIT("meio"), &address) && address == 0x8104);
    CHECK(!nasm_srcmap_symbol_address(&map, STR_LIT("outro"), &address));
    CHECK_STR(nasm_srcmap_symbol_at(&map, 0x8103), STR_LIT("inicio"));   /* ..start skipped */
    CHECK_STR(nasm_srcmap_symbol_at(&map, 0x9000), STR_LIT("meio"));
    CHECK_STR(nasm_srcmap_symbol_at(&map, 0x80FF), STR_LIT(""));
    CHECK(nasm_srcmap_first_address_in(&map, 0x8101, 0x9000, &address) && address == 0x8102);
    CHECK(!nasm_srcmap_first_address_in(&map, 0x8105, 0x9000, &address));
    arena_free(&arena);
}

/* The program's memory for test_verify: a code section whose second instruction changed. */
typedef struct {
    uint64_t base;
    uint8_t bytes[16];
} FakeMemory;

static bool read_fake(void *context, uint64_t address, size_t size, uint8_t *bytes) {
    const FakeMemory *memory = context;
    if (address < memory->base || address + size > memory->base + sizeof memory->bytes) {
        return false;
    }
    memcpy(bytes, memory->bytes + (address - memory->base), size);
    return true;
}

static void add_code_line(NasmSourceMap *map, int unit, uint64_t offset, const int16_t *code,
                          uint64_t size, int line) {
    NasmSourceLine source = {
        .unit = unit, .section = STR_LIT(".text"), .offset = offset, .size = size,
        .code = code, .file = STR_LIT("C:\\prog\\main.asm"), .line = line,
        .text = STR_LIT("x"),
    };
    nasm_srcmap_add_line(map, &source);
}

static void test_verify(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    static const int16_t sub_rsp[] = { 0x48, 0x83, 0xEC, 0x28 };
    static const int16_t call[] = { 0xE8, -1, -1, -1, -1 };       /* the target is relocated */
    NasmSourceMap map;
    nasm_srcmap_init(&map, &arena);
    add_code_line(&map, 0, 0, sub_rsp, 4, 10);
    add_code_line(&map, 0, 4, call, 5, 11);
    add_code_line(&map, 1, 0, sub_rsp, 4, 20);
    nasm_srcmap_set_base(&map, 0, STR_LIT(".text"), 0x1000);
    nasm_srcmap_set_base(&map, 1, STR_LIT(".text"), 0x1009);
    FakeMemory memory = { 0x1000, { 0x48, 0x83, 0xEC, 0x28, 0xE8, 1, 2, 3, 4,
                                    0x48, 0x83, 0xEC, 0x20 } };   /* unit 1: sub rsp, 32 */
    nasm_srcmap_verify(&map, read_fake, &memory);
    CHECK(map.mismatches.count == 1);
    CHECK(((NasmMismatch *)vec_at(&map.mismatches, 0))->unit == 1);
    CHECK(nasm_srcmap_lookup(&map, 0x1004) != nullptr);           /* unit 0 matches */
    CHECK(nasm_srcmap_lookup(&map, 0x1009) == nullptr);           /* unit 1 lost its base */
    CHECK(nasm_srcmap_is_mismatched_line(&map, STR_LIT("c:/prog/MAIN.asm"), 20));
    CHECK(!nasm_srcmap_is_mismatched_line(&map, STR_LIT("C:\\prog\\main.asm"), 10));

    /* Memory that cannot be read proves nothing: the section stays. */
    NasmSourceMap other;
    nasm_srcmap_init(&other, &arena);
    add_code_line(&other, 0, 0, sub_rsp, 4, 10);
    nasm_srcmap_set_base(&other, 0, STR_LIT(".text"), 0x5000);
    nasm_srcmap_verify(&other, read_fake, &memory);
    CHECK(other.mismatches.count == 0 && nasm_srcmap_lookup(&other, 0x5000) != nullptr);
    arena_free(&arena);
}

int main(void) {
    test_listing();
    test_listing_bytes();
    test_search();
    test_verify();
    return check_exit_code();
}
