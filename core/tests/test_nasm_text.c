/*
 * tests/test_nasm_text.c — comments, strings, lines and quoting of NASM source text.
 */
#include "nasm/text.h"
#include "tests/check.h"

static void test_strip_comment(void) {
    CHECK_STR(nasm_strip_comment(STR_LIT("mov ax, 1 ; one")), STR_LIT("mov ax, 1 "));
    CHECK_STR(nasm_strip_comment(STR_LIT("db 'a;b', \";\" ; c")), STR_LIT("db 'a;b', \";\" "));
    CHECK_STR(nasm_strip_comment(STR_LIT("db `x;`")), STR_LIT("db `x;`"));
    CHECK_STR(nasm_strip_comment(STR_LIT("; all")), STR_LIT(""));
}

static void test_strings(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Error error;
    size_t end = 0;
    CHECK(nasm_string_end(STR_LIT("'abc' + 1"), 0, &end, &error) && end == 5);
    CHECK(nasm_string_end(STR_LIT("`a\\`b` x"), 0, &end, &error) && end == 6);
    CHECK(!nasm_string_end(STR_LIT("'abc"), 0, &end, &error));
    CHECK_STR(str_from_cstr(error.message), STR_LIT("string nao terminada: \"'abc\""));

    CHECK_STR(nasm_string_decode(&arena, STR_LIT("'a\\n'")), STR_LIT("a\\n"));
    CHECK_STR(nasm_string_decode(&arena, STR_LIT("`a\\n\\x41\\101\\0`")), STR_LIT("a\nAA\0"));
    CHECK_STR(nasm_string_decode(&arena, STR_LIT("`\\u20AC\\q`")), STR_LIT("\xE2\x82\xAC\\q"));
    arena_free(&arena);
}

static void test_logical_lines(void) {
    Arena arena;
    arena_init(&arena, 4096);
    NasmLineReader reader;
    nasm_line_reader_init(&reader, STR_LIT("a ; x\r\n%define X 1 + \\\n  2 ; y\n\nlast"));
    NasmLogicalLine line;
    CHECK(nasm_next_logical_line(&arena, &reader, &line));
    CHECK(line.first_line == 1);
    CHECK_STR(line.code, STR_LIT("a"));
    CHECK(nasm_next_logical_line(&arena, &reader, &line));
    CHECK(line.first_line == 2);
    CHECK_STR(line.code, STR_LIT("%define X 1 +    2"));
    CHECK(nasm_next_logical_line(&arena, &reader, &line));
    CHECK(line.first_line == 4 && line.code.length == 0);
    CHECK(nasm_next_logical_line(&arena, &reader, &line));
    CHECK(line.first_line == 5);
    CHECK_STR(line.code, STR_LIT("last"));
    CHECK(!nasm_next_logical_line(&arena, &reader, &line));
    arena_free(&arena);
}

static void test_quote(void) {
    Arena arena;
    arena_init(&arena, 4096);
    CHECK_STR(nasm_quote(&arena, STR_LIT("mov ax")), STR_LIT("'mov ax'"));
    CHECK_STR(nasm_quote(&arena, STR_LIT("it's")), STR_LIT("\"it's\""));
    CHECK_STR(nasm_quote(&arena, STR_LIT("a'\"\\\t\x01")), STR_LIT("'a\\'\"\\\\\\t\\x01'"));
    CHECK_STR(nasm_quote(&arena, STR_LIT("ação")), STR_LIT("'ação'"));
    CHECK_STR(nasm_quote_bytes(&arena, STR_LIT("ab\xC3\xA7\n")), STR_LIT("b'ab\\xc3\\xa7\\n'"));
    arena_free(&arena);
}

int main(void) {
    test_strip_comment();
    test_strings();
    test_logical_lines();
    test_quote();
    return check_exit_code();
}
