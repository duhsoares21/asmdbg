/*
 * tests/test_docs_source_page.c — the page model: keywords, span normalization, plain text
 * and JSON. tests/test_core_docs.py compares whole imported pages with the Python version.
 */
#include "base/json.h"
#include "check.h"
#include "docs/source_page.h"

static void test_split_keyword(void) {
    Str prefix;
    Str term;
    Str anchor;
    docs_split_keyword(STR_LIT("@!%macro#section-4.3"), &prefix, &term, &anchor);
    CHECK_STR(prefix, STR_LIT("@!"));
    CHECK_STR(term, STR_LIT("%macro"));
    CHECK_STR(anchor, STR_LIT("section-4.3"));
    docs_split_keyword(STR_LIT("!#include"), &prefix, &term, &anchor);
    CHECK_STR(term, STR_LIT("#include"));
    CHECK_STR(anchor, STR_LIT(""));
}

static void push(Vec *spans, const char *text, DocsFormat format) {
    *(DocsSpan *)vec_push(spans) = (DocsSpan){ str_from_cstr(text), format, STR_LIT("") };
}

static void test_normalize(Arena *arena) {
    Vec spans;
    vec_init(&spans, arena, sizeof(DocsSpan));
    push(&spans, "  one\n\t", DOCS_FORMAT_PLAIN);
    push(&spans, "two \u2028 ", DOCS_FORMAT_PLAIN);
    push(&spans, " three", DOCS_FORMAT_CODE);
    push(&spans, "", DOCS_FORMAT_BOLD);
    push(&spans, "  ", DOCS_FORMAT_ITALIC);
    Vec normalized = docs_spans_normalize(arena, &spans);
    CHECK(normalized.count == 2);
    CHECK_STR(((DocsSpan *)vec_at(&normalized, 0))->text, STR_LIT("one two\n"));
    CHECK_STR(((DocsSpan *)vec_at(&normalized, 1))->text, STR_LIT("three"));
}

static void test_text_and_json(Arena *arena) {
    DocsSourcePage *page = docs_source_page_new(arena, STR_LIT("nasm/1"), STR_LIT("nasm"),
                                                STR_LIT("Intro"), STR_LIT("chapter"));
    DocsBlock *heading = docs_block_new(arena, DOCS_BLOCK_HEADING);
    heading->level = 1;
    push(&heading->spans, "Intro", DOCS_FORMAT_PLAIN);
    DocsBlock *code = docs_block_new(arena, DOCS_BLOCK_CODE);
    code->language = STR_LIT("nasm");
    code->text = STR_LIT("ret");
    *(DocsBlock **)vec_push(&page->blocks) = heading;
    *(DocsBlock **)vec_push(&page->blocks) = code;
    CHECK_STR(docs_blocks_text(arena, &page->blocks), STR_LIT("Intro\nret"));

    StrBuilder json;
    str_builder_init(&json, arena);
    json_write(&json, docs_source_page_json(arena, page), 0);
    CHECK_STR(str_builder_result(&json),
              STR_LIT("{\"id\": \"nasm/1\", \"library\": \"nasm\", \"title\": \"Intro\", "
                      "\"kind\": \"chapter\", \"signature\": \"\", \"parent\": \"\", "
                      "\"blocks\": [{\"t\": \"h\", \"level\": 1, \"id\": \"\", "
                      "\"spans\": [{\"x\": \"Intro\", \"f\": \"\"}]}, "
                      "{\"t\": \"code\", \"lang\": \"nasm\", \"text\": \"ret\"}]}"));
}

int main(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    test_split_keyword();
    test_normalize(&arena);
    test_text_and_json(&arena);
    arena_free(&arena);
    return check_exit_code();
}
