/*
 * docs/html_blocks.c — HtmlBlocks of asmdbg/docs/model.py over the tokens of docs/html.
 *
 * The converter keeps the open structure as Python did: a stack of block lists (the page,
 * then the item of each open <li>), the open lists, the paragraph or heading being filled
 * with spans, the formats and links in effect, and the table being read (one at a time: a
 * table inside a cell replaces the outer one, as it did there).
 */
#include "docs/html_blocks.h"

#include "docs/html.h"
#include "docs/text.h"

typedef enum : uint8_t {
    INLINE_NONE,
    INLINE_PARAGRAPH,
    INLINE_HEADING,
} InlineKind;

typedef struct {
    Arena *arena;
    const DocsHtmlBlocksHooks *hooks;
    Vec root;                   /* DocsBlock * */
    Vec stack;                  /* Vec * of open block lists; the last receives new blocks */
    Vec lists;                  /* DocsBlock * of open lists */
    InlineKind inline_kind;
    Vec inline_spans;           /* DocsSpan of the paragraph or heading being filled */
    int heading_level;
    Str heading_id;
    Vec formats;                /* DocsFormat, plus FORMAT_NONE for a <span> */
    Vec links;                  /* Str, empty for an <a> without a target */
    bool in_pre;
    StrBuilder pre_text;
    DocsBlock *table;
    bool in_cell;
    Vec cell;                   /* DocsSpan */
    int skip_depth;             /* inside <nav>, <script>, <style> */
} Converter;

/* A <span> pushes a format that does not change the one in effect. */
constexpr int FORMAT_NONE = -1;

static Vec *open_list(const Converter *converter) {
    return *(Vec **)vec_at(&converter->stack, converter->stack.count - 1);
}

static void add_block(Converter *converter, DocsBlock *block) {
    *(DocsBlock **)vec_push(open_list(converter)) = block;
}

static DocsFormat current_format(const Converter *converter) {
    for (size_t i = converter->formats.count; i > 0; i--) {
        int format = *(int *)vec_at(&converter->formats, i - 1);
        if (format != FORMAT_NONE && format != DOCS_FORMAT_PLAIN) {
            return (DocsFormat)format;
        }
    }
    return DOCS_FORMAT_PLAIN;
}

static Str current_link(const Converter *converter) {
    for (size_t i = converter->links.count; i > 0; i--) {
        Str link = *(Str *)vec_at(&converter->links, i - 1);
        if (link.length > 0) {
            return link;
        }
    }
    return STR_LIT("");
}

/* ------------------------------------------------------------------ paragraphs and headings */

static void close_inline(Converter *converter) {
    if (converter->inline_kind == INLINE_NONE) {
        return;
    }
    Vec spans = docs_spans_normalize(converter->arena, &converter->inline_spans);
    InlineKind kind = converter->inline_kind;
    converter->inline_kind = INLINE_NONE;
    if (spans.count == 0) {
        return;
    }
    if (kind == INLINE_PARAGRAPH) {
        DocsBlock *block = docs_block_new(converter->arena, DOCS_BLOCK_PARAGRAPH);
        block->spans = spans;
        add_block(converter, block);
        return;
    }
    const DocsHtmlBlocksHooks *hooks = converter->hooks;
    DocsBlock *block;
    if (hooks != nullptr && hooks->heading != nullptr) {
        block = hooks->heading(hooks->context, converter->arena, converter->heading_level,
                               converter->heading_id, spans);
    } else {
        block = docs_block_new(converter->arena, DOCS_BLOCK_HEADING);
        block->level = converter->heading_level;
        block->id = converter->heading_id;
        block->spans = spans;
    }
    if (block != nullptr) {
        add_block(converter, block);
    }
}

static void open_inline(Converter *converter, InlineKind kind) {
    close_inline(converter);
    converter->inline_kind = kind;
    vec_init(&converter->inline_spans, converter->arena, sizeof(DocsSpan));
}

static void add_text(Converter *converter, Str text) {
    if (converter->skip_depth > 0) {
        return;
    }
    if (converter->in_pre) {
        str_builder_append(&converter->pre_text, text);
        return;
    }
    DocsSpan span = { text, current_format(converter), current_link(converter) };
    if (converter->in_cell) {
        *(DocsSpan *)vec_push(&converter->cell) = span;
        return;
    }
    if (converter->inline_kind == INLINE_NONE) {
        if (docs_text_is_blank(text)) {
            return;
        }
        open_inline(converter, INLINE_PARAGRAPH);
    }
    *(DocsSpan *)vec_push(&converter->inline_spans) = span;
}

/* ------------------------------------------------------------------ tags */

static bool is_skipped_element(Str tag) {
    return str_equal(tag, STR_LIT("nav")) || str_equal(tag, STR_LIT("script"))
           || str_equal(tag, STR_LIT("style"));
}

static int heading_level_of(Str tag) {
    if (tag.length == 2 && tag.data[0] == 'h' && tag.data[1] >= '1' && tag.data[1] <= '6') {
        return tag.data[1] - '0';
    }
    return 0;
}

static bool is_any(Str tag, const char *const *names) {
    for (size_t i = 0; names[i] != nullptr; i++) {
        if (str_equal(tag, str_from_cstr(names[i]))) {
            return true;
        }
    }
    return false;
}

static const char *const CODE_TAGS[] = { "code", "tt", "kbd", "samp", nullptr };
static const char *const ITALIC_TAGS[] = { "em", "i", "var", "cite", nullptr };
static const char *const BOLD_TAGS[] = { "strong", "b", nullptr };

static void push_format(Converter *converter, int format) {
    *(int *)vec_push(&converter->formats) = format;
}

static Str resolve_link(Converter *converter, Str href) {
    const DocsHtmlBlocksHooks *hooks = converter->hooks;
    if (hooks == nullptr || hooks->link == nullptr) {
        return href;
    }
    return hooks->link(hooks->context, converter->arena, href);
}

static void start_cell(Converter *converter, Str tag) {
    Vec *rows = &converter->table->rows;
    if (str_equal(tag, STR_LIT("th")) && rows->count == 1) {
        converter->table->has_header = true;
    }
    converter->in_cell = true;
    vec_init(&converter->cell, converter->arena, sizeof(DocsSpan));
}

static void start_tag(Converter *converter, const DocsHtmlToken *token) {
    Str tag = token->text;
    if (converter->skip_depth > 0) {
        converter->skip_depth += is_skipped_element(tag) ? 1 : 0;
        return;
    }
    if (is_skipped_element(tag)) {
        converter->skip_depth = 1;
        return;
    }
    if (converter->in_pre) {
        return;
    }

    int level = heading_level_of(tag);
    if (str_equal(tag, STR_LIT("pre"))) {
        close_inline(converter);
        converter->in_pre = true;
        str_builder_init(&converter->pre_text, converter->arena);
    } else if (level > 0) {
        open_inline(converter, INLINE_HEADING);
        converter->heading_level = level;
        converter->heading_id = docs_html_attribute(&token->attributes, STR_LIT("id"));
    } else if (str_equal(tag, STR_LIT("p"))) {
        if (!converter->in_cell) {
            open_inline(converter, INLINE_PARAGRAPH);
        }
    } else if (str_equal(tag, STR_LIT("ul")) || str_equal(tag, STR_LIT("ol"))) {
        close_inline(converter);
        DocsBlock *list = docs_block_new(converter->arena, DOCS_BLOCK_LIST);
        list->is_ordered = str_equal(tag, STR_LIT("ol"));
        add_block(converter, list);
        *(DocsBlock **)vec_push(&converter->lists) = list;
    } else if (str_equal(tag, STR_LIT("li"))) {
        close_inline(converter);
        if (converter->lists.count > 0) {
            DocsBlock *list = *(DocsBlock **)vec_at(&converter->lists, converter->lists.count - 1);
            Vec *item = arena_alloc(converter->arena, sizeof(Vec));
            vec_init(item, converter->arena, sizeof(DocsBlock *));
            *(Vec **)vec_push(&list->items) = item;
            *(Vec **)vec_push(&converter->stack) = item;
        }
    } else if (str_equal(tag, STR_LIT("table"))) {
        close_inline(converter);
        converter->table = docs_block_new(converter->arena, DOCS_BLOCK_TABLE);
    } else if (str_equal(tag, STR_LIT("tr")) && converter->table != nullptr) {
        Vec *row = vec_push(&converter->table->rows);
        vec_init(row, converter->arena, sizeof(Vec));
    } else if ((str_equal(tag, STR_LIT("td")) || str_equal(tag, STR_LIT("th")))
               && converter->table != nullptr) {
        start_cell(converter, tag);
    } else if (str_equal(tag, STR_LIT("br"))) {
        add_text(converter, DOCS_LINE_BREAK);
    } else if (is_any(tag, CODE_TAGS)) {
        push_format(converter, DOCS_FORMAT_CODE);
    } else if (is_any(tag, ITALIC_TAGS)) {
        push_format(converter, DOCS_FORMAT_ITALIC);
    } else if (is_any(tag, BOLD_TAGS)) {
        push_format(converter, DOCS_FORMAT_BOLD);
    } else if (str_equal(tag, STR_LIT("a"))) {
        Str href = docs_html_attribute(&token->attributes, STR_LIT("href"));
        *(Str *)vec_push(&converter->links) = href.length > 0 ? resolve_link(converter, href)
                                                              : STR_LIT("");
    } else if (str_equal(tag, STR_LIT("span"))) {
        push_format(converter, FORMAT_NONE);
    }
}

static Str language_of(const Converter *converter, Str text) {
    const DocsHtmlBlocksHooks *hooks = converter->hooks;
    if (hooks == nullptr || hooks->code_language == nullptr) {
        return STR_LIT("text");
    }
    return hooks->code_language(hooks->context, text);
}

/* The text of a <pre> as model.py kept it: "\n" line ends, no white space at line ends, no
   empty lines around it. */
static void end_pre(Converter *converter) {
    Arena *arena = converter->arena;
    Str raw = str_builder_result(&converter->pre_text);
    raw = docs_text_replace(arena, raw, STR_LIT("\r\n"), STR_LIT("\n"));
    raw = docs_text_replace(arena, raw, STR_LIT("\r"), STR_LIT("\n"));
    StrBuilder lines;
    str_builder_init(&lines, arena);
    size_t begin = 0;
    for (size_t at = 0; at <= raw.length; at++) {
        if (at == raw.length || raw.data[at] == '\n') {
            if (begin > 0) {
                str_builder_append_char(&lines, '\n');
            }
            str_builder_append(&lines, docs_text_rstrip(str_slice(raw, begin, at)));
            begin = at + 1;
        }
    }
    Str text = str_builder_result(&lines);
    while (text.length > 0 && text.data[0] == '\n') {
        text = str_slice(text, 1, text.length);
    }
    while (text.length > 0 && text.data[text.length - 1] == '\n') {
        text.length -= 1;
    }
    converter->in_pre = false;
    if (!docs_text_is_blank(text)) {
        DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_CODE);
        block->language = language_of(converter, text);
        block->text = text;
        add_block(converter, block);
    }
}

static void end_table(Converter *converter) {
    DocsBlock *table = converter->table;
    Vec rows;
    vec_init(&rows, converter->arena, sizeof(Vec));
    for (size_t i = 0; i < table->rows.count; i++) {
        Vec *row = vec_at(&table->rows, i);
        if (row->count > 0) {
            *(Vec *)vec_push(&rows) = *row;
        }
    }
    table->rows = rows;
    if (rows.count > 0) {
        add_block(converter, table);
    }
    converter->table = nullptr;
}

static void end_tag(Converter *converter, Str tag) {
    if (converter->skip_depth > 0) {
        converter->skip_depth -= is_skipped_element(tag) ? 1 : 0;
        return;
    }
    if (converter->in_pre) {
        if (str_equal(tag, STR_LIT("pre"))) {
            end_pre(converter);
        }
        return;
    }
    if (heading_level_of(tag) > 0 || str_equal(tag, STR_LIT("p"))) {
        if (!converter->in_cell) {
            close_inline(converter);
        }
    } else if (str_equal(tag, STR_LIT("li"))) {
        close_inline(converter);
        if (converter->stack.count > 1) {
            converter->stack.count -= 1;
        }
    } else if (str_equal(tag, STR_LIT("ul")) || str_equal(tag, STR_LIT("ol"))) {
        close_inline(converter);
        if (converter->lists.count > 0) {
            converter->lists.count -= 1;
        }
    } else if ((str_equal(tag, STR_LIT("td")) || str_equal(tag, STR_LIT("th")))
               && converter->table != nullptr && converter->in_cell) {
        Vec *rows = &converter->table->rows;
        if (rows->count > 0) {
            Vec *row = vec_at(rows, rows->count - 1);
            *(Vec *)vec_push(row) = docs_spans_normalize(converter->arena, &converter->cell);
        }
        converter->in_cell = false;
    } else if (str_equal(tag, STR_LIT("table")) && converter->table != nullptr) {
        end_table(converter);
    } else if (is_any(tag, CODE_TAGS) || is_any(tag, ITALIC_TAGS) || is_any(tag, BOLD_TAGS)
               || str_equal(tag, STR_LIT("span"))) {
        if (converter->formats.count > 0) {
            converter->formats.count -= 1;
        }
    } else if (str_equal(tag, STR_LIT("a"))) {
        if (converter->links.count > 0) {
            converter->links.count -= 1;
        }
    }
}

Vec docs_html_blocks(Arena *arena, Str html, const DocsHtmlBlocksHooks *hooks) {
    Converter converter = { .arena = arena, .hooks = hooks };
    vec_init(&converter.root, arena, sizeof(DocsBlock *));
    vec_init(&converter.stack, arena, sizeof(Vec *));
    vec_init(&converter.lists, arena, sizeof(DocsBlock *));
    vec_init(&converter.formats, arena, sizeof(int));
    vec_init(&converter.links, arena, sizeof(Str));
    *(Vec **)vec_push(&converter.stack) = &converter.root;

    Vec tokens = docs_html_tokens(arena, html);
    for (size_t i = 0; i < tokens.count; i++) {
        const DocsHtmlToken *token = vec_at(&tokens, i);
        switch (token->kind) {
        case DOCS_HTML_START:
            start_tag(&converter, token);
            break;
        case DOCS_HTML_END:
            end_tag(&converter, token->text);
            break;
        case DOCS_HTML_EMPTY:       /* HTMLParser's default: a start tag, then an end tag */
            start_tag(&converter, token);
            end_tag(&converter, token->text);
            break;
        case DOCS_HTML_TEXT:
            add_text(&converter, token->text);
            break;
        }
    }
    close_inline(&converter);
    return converter.root;
}
