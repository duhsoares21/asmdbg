/*
 * docs/source_page.c — the page model: spans, blocks, plain text and JSON. See source_page.h.
 */
#include "docs/source_page.h"

#include <string.h>

#include "docs/text.h"

const Str DOCS_LINE_BREAK = { "\u2028", 3 };

DocsSourcePage *docs_source_page_new(Arena *arena, Str id, Str library, Str title, Str kind) {
    DocsSourcePage *page = arena_alloc(arena, sizeof(DocsSourcePage));
    page->id = id;
    page->library = library;
    page->title = title;
    page->kind = kind;
    vec_init(&page->blocks, arena, sizeof(DocsBlock *));
    vec_init(&page->keywords, arena, sizeof(Str));
    map_init(&page->anchors, arena);
    return page;
}

void docs_source_page_set_anchor(DocsSourcePage *page, Arena *arena, Str anchor, Str title) {
    Str *stored = arena_alloc(arena, sizeof(Str));
    *stored = title;
    map_put(&page->anchors, anchor, stored);
}

DocsBlock *docs_block_new(Arena *arena, DocsBlockKind kind) {
    DocsBlock *block = arena_alloc(arena, sizeof(DocsBlock));
    block->kind = kind;
    vec_init(&block->spans, arena, sizeof(DocsSpan));
    vec_init(&block->items, arena, sizeof(Vec *));
    vec_init(&block->labels, arena, sizeof(Str));
    vec_init(&block->rows, arena, sizeof(Vec));
    vec_init(&block->variants, arena, sizeof(DocsExampleVariant));
    vec_init(&block->notes, arena, sizeof(Vec));
    return block;
}

void docs_split_keyword(Str keyword, Str *prefix, Str *term, Str *anchor) {
    size_t body = 0;
    while (body < keyword.length
           && strchr("@!~", keyword.data[body]) != nullptr) {
        body += 1;
    }
    *prefix = str_slice(keyword, 0, body);
    size_t cut = body + 1;
    while (cut < keyword.length && keyword.data[cut] != '#') {
        cut += 1;
    }
    if (cut >= keyword.length) {
        *term = str_slice(keyword, body, keyword.length);
        *anchor = STR_LIT("");
        return;
    }
    *term = str_slice(keyword, body, cut);
    *anchor = str_slice(keyword, cut + 1, keyword.length);
}

/* ------------------------------------------------------------------ spans */

/* White space as model.py's _WS sees it: ASCII white space and the no-break space, but not
   the other Unicode spaces nor the line break U+2028, which must survive this step. */
static size_t html_space_length(Str text, size_t at) {
    char c = text.data[at];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v') {
        return 1;
    }
    return at + 1 < text.length && (uint8_t)c == 0xC2 && (uint8_t)text.data[at + 1] == 0xA0 ? 2 : 0;
}

static void append_collapsed(StrBuilder *out, Str text) {
    size_t at = 0;
    while (at < text.length) {
        size_t length = html_space_length(text, at);
        if (length == 0) {
            str_builder_append_char(out, text.data[at]);
            at += 1;
            continue;
        }
        while (at < text.length && (length = html_space_length(text, at)) > 0) {
            at += length;
        }
        str_builder_append_char(out, ' ');
    }
}

/* re.sub(" ?\u2028 ?", "\n", text). */
static Str break_lines(Arena *arena, Str text) {
    size_t found;
    if (!str_find(text, DOCS_LINE_BREAK, &found)) {
        return text;
    }
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        size_t start = at;
        if (text.data[at] == ' ') {
            start += 1;
        }
        if (str_starts_with(str_slice(text, start, text.length), DOCS_LINE_BREAK)) {
            at = start + DOCS_LINE_BREAK.length;
            if (at < text.length && text.data[at] == ' ') {
                at += 1;
            }
            str_builder_append_char(&out, '\n');
            continue;
        }
        str_builder_append_char(&out, text.data[at]);
        at += 1;
    }
    return str_builder_result(&out);
}

static bool same_style(const DocsSpan *a, const DocsSpan *b) {
    return a->format == b->format && str_equal(a->link, b->link);
}

Vec docs_spans_normalize(Arena *arena, const Vec *spans) {
    Vec joined;
    vec_init(&joined, arena, sizeof(DocsSpan));
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t i = 0; i < spans->count; i++) {
        const DocsSpan *span = vec_at(spans, i);
        if (span->text.length == 0) {
            continue;
        }
        if (joined.count > 0 && same_style(vec_at(&joined, joined.count - 1), span)) {
            append_collapsed(&text, span->text);
            continue;
        }
        if (joined.count > 0) {
            ((DocsSpan *)vec_at(&joined, joined.count - 1))->text = str_builder_result(&text);
            str_builder_init(&text, arena);
        }
        DocsSpan *added = vec_push(&joined);
        *added = *span;
        append_collapsed(&text, span->text);
    }
    if (joined.count > 0) {
        ((DocsSpan *)vec_at(&joined, joined.count - 1))->text = str_builder_result(&text);
    }

    DocsSpan *items = joined.items;
    for (size_t i = 0; i < joined.count; i++) {
        items[i].text = break_lines(arena, items[i].text);
    }
    for (size_t i = 1; i < joined.count; i++) {
        if (str_ends_with(items[i - 1].text, STR_LIT("\n"))) {
            while (items[i].text.length > 0 && items[i].text.data[0] == ' ') {
                items[i].text = str_slice(items[i].text, 1, items[i].text.length);
            }
        }
    }
    if (joined.count > 0) {
        items[0].text = docs_text_lstrip(items[0].text);
        items[joined.count - 1].text = docs_text_rstrip(items[joined.count - 1].text);
    }

    Vec result;
    vec_init(&result, arena, sizeof(DocsSpan));
    for (size_t i = 0; i < joined.count; i++) {
        if (items[i].text.length > 0) {
            *(DocsSpan *)vec_push(&result) = items[i];
        }
    }
    return result;
}

Str docs_spans_text(Arena *arena, const Vec *spans) {
    StrBuilder out;
    str_builder_init(&out, arena);
    for (size_t i = 0; i < spans->count; i++) {
        str_builder_append(&out, ((const DocsSpan *)vec_at(spans, i))->text);
    }
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ plain text */

static void add_line(StrBuilder *out, Str line) {
    if (line.length == 0) {
        return;
    }
    if (out->length > 0) {
        str_builder_append_char(out, '\n');
    }
    str_builder_append(out, line);
}

Str docs_blocks_text(Arena *arena, const Vec *blocks) {
    StrBuilder out;
    str_builder_init(&out, arena);
    for (size_t i = 0; i < blocks->count; i++) {
        const DocsBlock *block = *(DocsBlock **)vec_at(blocks, i);
        switch (block->kind) {
        case DOCS_BLOCK_HEADING:
        case DOCS_BLOCK_PARAGRAPH:
            add_line(&out, docs_spans_text(arena, &block->spans));
            break;
        case DOCS_BLOCK_CODE:
            add_line(&out, block->text);
            break;
        case DOCS_BLOCK_LIST:
            for (size_t k = 0; k < block->items.count; k++) {
                add_line(&out, docs_blocks_text(arena, *(Vec **)vec_at(&block->items, k)));
            }
            break;
        case DOCS_BLOCK_TABLE:
            for (size_t r = 0; r < block->rows.count; r++) {
                const Vec *row = vec_at(&block->rows, r);
                StrBuilder line;
                str_builder_init(&line, arena);
                for (size_t c = 0; c < row->count; c++) {
                    if (c > 0) {
                        str_builder_append_char(&line, ' ');
                    }
                    str_builder_append(&line, docs_spans_text(arena, vec_at(row, c)));
                }
                add_line(&out, str_builder_result(&line));
            }
            break;
        case DOCS_BLOCK_EXAMPLE:
            for (size_t k = 0; k < block->variants.count; k++) {
                const DocsExampleVariant *variant = vec_at(&block->variants, k);
                if (str_equal(variant->language, STR_LIT("c"))) {
                    add_line(&out, variant->text);
                }
            }
            break;
        }
    }
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ JSON */

static const char *const FORMAT_NAMES[] = { "", "c", "i", "b" };

static void set_string(Arena *arena, Value *object, Str key, Str text) {
    value_object_set(object, key, value_new_string(arena, text));
}

static Value *spans_json(Arena *arena, const Vec *spans) {
    Value *array = value_new_array(arena);
    for (size_t i = 0; i < spans->count; i++) {
        const DocsSpan *span = vec_at(spans, i);
        Value *item = value_new_object(arena);
        set_string(arena, item, STR_LIT("x"), span->text);
        set_string(arena, item, STR_LIT("f"), str_from_cstr(FORMAT_NAMES[span->format]));
        if (span->link.length > 0) {
            set_string(arena, item, STR_LIT("l"), span->link);
        }
        value_array_push(array, item);
    }
    return array;
}

/* {"t": "example", "variants": [{"lang", "text"}...], "official", "notes": {"nasm": [spans...]},
   "missing": {"nasm": reason}}; notes and missing only when there are any. The Win32 pages
   write "official" before "variants": the order is part of the JSON the index stores. */
static void example_json(Arena *arena, Value *object, const DocsBlock *block) {
    set_string(arena, object, STR_LIT("t"), STR_LIT("example"));
    Value *official = value_new_bool(arena, block->is_official);
    if (block->is_official_first) {
        value_object_set(object, STR_LIT("official"), official);
    }
    Value *variants = value_new_array(arena);
    for (size_t i = 0; i < block->variants.count; i++) {
        const DocsExampleVariant *variant = vec_at(&block->variants, i);
        Value *item = value_new_object(arena);
        set_string(arena, item, STR_LIT("lang"), variant->language);
        set_string(arena, item, STR_LIT("text"), variant->text);
        value_array_push(variants, item);
    }
    value_object_set(object, STR_LIT("variants"), variants);
    if (!block->is_official_first) {
        value_object_set(object, STR_LIT("official"), official);
    }
    if (block->notes.count > 0) {
        Value *notes = value_new_array(arena);
        for (size_t i = 0; i < block->notes.count; i++) {
            value_array_push(notes, spans_json(arena, vec_at(&block->notes, i)));
        }
        Value *by_language = value_new_object(arena);
        value_object_set(by_language, STR_LIT("nasm"), notes);
        value_object_set(object, STR_LIT("notes"), by_language);
    }
    if (block->missing.length > 0) {
        Value *by_language = value_new_object(arena);
        set_string(arena, by_language, STR_LIT("nasm"), block->missing);
        value_object_set(object, STR_LIT("missing"), by_language);
    }
}

static Value *block_json(Arena *arena, const DocsBlock *block) {
    Value *object = value_new_object(arena);
    switch (block->kind) {
    case DOCS_BLOCK_HEADING:
        set_string(arena, object, STR_LIT("t"), STR_LIT("h"));
        value_object_set(object, STR_LIT("level"), value_new_integer(arena, block->level));
        set_string(arena, object, STR_LIT("id"), block->id);
        value_object_set(object, STR_LIT("spans"), spans_json(arena, &block->spans));
        break;
    case DOCS_BLOCK_PARAGRAPH:
        set_string(arena, object, STR_LIT("t"), STR_LIT("p"));
        value_object_set(object, STR_LIT("spans"), spans_json(arena, &block->spans));
        break;
    case DOCS_BLOCK_CODE:
        set_string(arena, object, STR_LIT("t"), STR_LIT("code"));
        set_string(arena, object, STR_LIT("lang"), block->language);
        set_string(arena, object, STR_LIT("text"), block->text);
        break;
    case DOCS_BLOCK_LIST: {
        set_string(arena, object, STR_LIT("t"), STR_LIT("list"));
        value_object_set(object, STR_LIT("ordered"), value_new_bool(arena, block->is_ordered));
        Value *items = value_new_array(arena);
        for (size_t i = 0; i < block->items.count; i++) {
            value_array_push(items, docs_blocks_json(arena, *(Vec **)vec_at(&block->items, i)));
        }
        value_object_set(object, STR_LIT("items"), items);
        if (block->has_labels) {
            Value *labels = value_new_array(arena);
            for (size_t i = 0; i < block->labels.count; i++) {
                Str label = *(Str *)vec_at(&block->labels, i);
                value_array_push(labels, value_new_string(arena, label));
            }
            value_object_set(object, STR_LIT("labels"), labels);
        }
        break;
    }
    case DOCS_BLOCK_TABLE: {
        set_string(arena, object, STR_LIT("t"), STR_LIT("table"));
        value_object_set(object, STR_LIT("header"), value_new_bool(arena, block->has_header));
        Value *rows = value_new_array(arena);
        for (size_t r = 0; r < block->rows.count; r++) {
            const Vec *row = vec_at(&block->rows, r);
            Value *cells = value_new_array(arena);
            for (size_t c = 0; c < row->count; c++) {
                value_array_push(cells, spans_json(arena, vec_at(row, c)));
            }
            value_array_push(rows, cells);
        }
        value_object_set(object, STR_LIT("rows"), rows);
        break;
    }
    case DOCS_BLOCK_EXAMPLE:
        example_json(arena, object, block);
        break;
    }
    return object;
}

Value *docs_blocks_json(Arena *arena, const Vec *blocks) {
    Value *array = value_new_array(arena);
    for (size_t i = 0; i < blocks->count; i++) {
        value_array_push(array, block_json(arena, *(DocsBlock **)vec_at(blocks, i)));
    }
    return array;
}

Value *docs_source_page_json(Arena *arena, const DocsSourcePage *page) {
    Value *object = value_new_object(arena);
    set_string(arena, object, STR_LIT("id"), page->id);
    set_string(arena, object, STR_LIT("library"), page->library);
    set_string(arena, object, STR_LIT("title"), page->title);
    set_string(arena, object, STR_LIT("kind"), page->kind);
    set_string(arena, object, STR_LIT("signature"), page->signature);
    set_string(arena, object, STR_LIT("parent"), page->parent);
    value_object_set(object, STR_LIT("blocks"), docs_blocks_json(arena, &page->blocks));
    return object;
}
