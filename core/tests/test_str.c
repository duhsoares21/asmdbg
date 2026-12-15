/*
 * tests/test_str.c — Str views and the StrBuilder.
 */
#include <string.h>

#include "base/str.h"
#include "tests/check.h"

static void test_comparisons(void) {
    Str text = STR_LIT("section .text");
    CHECK(str_equal(text, str_from_cstr("section .text")));
    CHECK(!str_equal(text, STR_LIT("section .data")));
    CHECK(str_equal(STR_LIT(""), (Str){ nullptr, 0 }));
    CHECK(str_starts_with(text, STR_LIT("section")));
    CHECK(!str_starts_with(STR_LIT("sec"), STR_LIT("section")));
    CHECK(str_ends_with(text, STR_LIT(".text")));
    CHECK(!str_ends_with(text, STR_LIT(".data")));
}

static void test_slice_find_and_trim(void) {
    Str text = STR_LIT("mov rax, [rsp + 8]");
    CHECK_STR(str_slice(text, 4, 7), STR_LIT("rax"));

    size_t index = 0;
    CHECK(str_find(text, STR_LIT("rsp"), &index) && index == 10);
    CHECK(!str_find(text, STR_LIT("rbp"), &index));
    CHECK(!str_find(STR_LIT("ab"), STR_LIT("abc"), &index));

    CHECK_STR(str_trim(STR_LIT(" \t  push rbp \r\n")), STR_LIT("push rbp"));
    CHECK_STR(str_trim(STR_LIT("   ")), STR_LIT(""));
}

static void test_copies(void) {
    Arena arena;
    arena_init(&arena, 1024);
    char source[] = "label:";
    Str copy = str_copy(&arena, str_from_cstr(source));
    source[0] = 'X';
    CHECK_STR(copy, STR_LIT("label:"));

    char *cstr = str_to_cstr(&arena, STR_LIT("abc"));
    CHECK(strcmp(cstr, "abc") == 0);
    arena_free(&arena);
}

static void test_format(void) {
    Arena arena;
    arena_init(&arena, 1024);
    CHECK_STR(str_format(&arena, "%s:%d", "main.asm", 12), STR_LIT("main.asm:12"));

    char long_text[1001];
    memset(long_text, 'a', 1000);
    long_text[1000] = '\0';
    Str formatted = str_format(&arena, "[%s]", long_text);
    CHECK(formatted.length == 1002);
    CHECK(formatted.data[0] == '[' && formatted.data[1001] == ']');
    arena_free(&arena);
}

static void test_builder(void) {
    Arena arena;
    arena_init(&arena, 64);
    StrBuilder builder;
    str_builder_init(&builder, &arena);
    CHECK_STR(str_builder_result(&builder), STR_LIT(""));

    for (int i = 0; i < 100; i++) {
        str_builder_append_format(&builder, "%d,", i);
    }
    str_builder_append(&builder, STR_LIT("end"));
    str_builder_append_char(&builder, '!');
    Str result = str_builder_result(&builder);
    CHECK(str_starts_with(result, STR_LIT("0,1,2,3,")));
    CHECK(str_ends_with(result, STR_LIT("98,99,end!")));
    arena_free(&arena);
}

static void test_utf8(void) {
    Arena arena;
    arena_init(&arena, 64);
    StrBuilder builder;
    str_builder_init(&builder, &arena);
    str_builder_append_utf8(&builder, 'A');
    str_builder_append_utf8(&builder, 0xE9);     /* é */
    str_builder_append_utf8(&builder, 0x20AC);   /* € */
    str_builder_append_utf8(&builder, 0x1F600);  /* 😀 */
    CHECK_STR(str_builder_result(&builder), STR_LIT("A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"));
    arena_free(&arena);
}

int main(void) {
    test_comparisons();
    test_slice_find_and_trim();
    test_copies();
    test_format();
    test_builder();
    test_utf8();
    return check_exit_code();
}
