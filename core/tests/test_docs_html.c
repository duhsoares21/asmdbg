/*
 * tests/test_docs_html.c — the HTML reader and Python's white space rules on a few small
 * cases. tests/test_core_docs.py compares both, at length, with html.parser and html.unescape.
 */
#include "check.h"
#include "docs/html.h"
#include "docs/text.h"

static void test_unescape(Arena *arena) {
    CHECK_STR(docs_html_unescape(arena, STR_LIT("a &amp; b")), STR_LIT("a & b"));
    CHECK_STR(docs_html_unescape(arena, STR_LIT("&lt;&#62;&#x41;&#65")), STR_LIT("<>AA"));
    CHECK_STR(docs_html_unescape(arena, STR_LIT("&amp")), STR_LIT("&"));
    CHECK_STR(docs_html_unescape(arena, STR_LIT("&notit;")), STR_LIT("\u00acit;"));
    CHECK_STR(docs_html_unescape(arena, STR_LIT("&#128;&#0;&#1;")), STR_LIT("\u20ac\ufffd"));
    CHECK_STR(docs_html_unescape(arena, STR_LIT("&unknown; & &#;")), STR_LIT("&unknown; & &#;"));
    CHECK_STR(docs_html_unescape(arena, STR_LIT("&ensp;")), STR_LIT("\u2002"));
}

static void test_tokens(Arena *arena) {
    Str html = STR_LIT("<P Class='x' href=\"?a&amp;b&copy=1\">t<br/></p><!-- c -->&lt;");
    Vec tokens = docs_html_tokens(arena, html);
    CHECK(tokens.count == 5);
    const DocsHtmlToken *start = vec_at(&tokens, 0);
    CHECK(start->kind == DOCS_HTML_START);
    CHECK_STR(start->text, STR_LIT("p"));
    CHECK_STR(docs_html_attribute(&start->attributes, STR_LIT("class")), STR_LIT("x"));
    CHECK_STR(docs_html_attribute(&start->attributes, STR_LIT("href")), STR_LIT("?a&b&copy=1"));
    CHECK(((DocsHtmlToken *)vec_at(&tokens, 2))->kind == DOCS_HTML_EMPTY);
    CHECK(((DocsHtmlToken *)vec_at(&tokens, 3))->kind == DOCS_HTML_END);
    CHECK_STR(((DocsHtmlToken *)vec_at(&tokens, 4))->text, STR_LIT("<"));

    Vec script = docs_html_tokens(arena, STR_LIT("<script>a<b &amp;</script>"));
    CHECK(script.count == 3);
    CHECK_STR(((DocsHtmlToken *)vec_at(&script, 1))->text, STR_LIT("a<b &amp;"));
}

static void test_tree(Arena *arena) {
    DocsHtmlNode *root = docs_html_tree(arena, STR_LIT("<div class='a  b'><br><p>x</div>y"));
    CHECK(root->children.count == 2);
    DocsHtmlNode *div = docs_html_node_child(root, 0);
    CHECK(docs_html_node_has_class(div, STR_LIT("b")));
    CHECK(!docs_html_node_has_class(div, STR_LIT("a  b")));
    CHECK(div->children.count == 2);            /* <br> is void; </div> closes the open <p> */
    CHECK(docs_html_node_child(root, 1)->is_text);
}

static void test_text(Arena *arena) {
    CHECK_STR(docs_text_strip(STR_LIT("\u2002 a b\u00a0\n")), STR_LIT("a b"));
    Str spaced = STR_LIT("a \u2002\tb");
    CHECK_STR(docs_text_replace_spaces(arena, spaced, STR_LIT(" ")), STR_LIT("a b"));
    CHECK_STR(docs_text_strip_tags(arena, STR_LIT("a<b>c</b> <> d<")), STR_LIT("ac <> d<"));
    /* "< y <b>" counts as one tag, as for the regular expression. */
    CHECK_STR(docs_text_strip_tags(arena, STR_LIT("x < y <b>z")), STR_LIT("x z"));
    CHECK(docs_text_is_blank(STR_LIT(" \u2028 ")));
}

int main(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    test_unescape(&arena);
    test_tokens(&arena);
    test_tree(&arena);
    test_text(&arena);
    arena_free(&arena);
    return check_exit_code();
}
