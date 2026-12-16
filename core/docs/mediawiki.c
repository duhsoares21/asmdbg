/*
 * docs/mediawiki.c — cppreference's MediaWiki HTML into blocks. See mediawiki.h.
 *
 * Two walks over the tree, as in cppref.py: add_inline gathers the spans of running text
 * (formats, links, the stacked names of t-lines), and blocks_of/convert_block build blocks,
 * turning the text between block elements into paragraphs. Tables are where the templates
 * live, so convert_table dispatches on the table's class.
 */
#include "docs/mediawiki.h"

#include "docs/source_page.h"
#include "docs/text.h"

static bool is_one_of(Str text, const char *const *names) {
    for (size_t i = 0; names[i] != nullptr; i++) {
        if (str_equal(text, str_from_cstr(names[i]))) {
            return true;
        }
    }
    return false;
}

static bool has_class(const DocsHtmlNode *node, const char *name) {
    return docs_html_node_has_class(node, str_from_cstr(name));
}

static bool has_any_class(const DocsHtmlNode *node, const char *const *names) {
    for (size_t i = 0; names[i] != nullptr; i++) {
        if (has_class(node, names[i])) {
            return true;
        }
    }
    return false;
}

static bool is_tag(const DocsHtmlNode *node, const char *tag) {
    return docs_html_node_is(node, str_from_cstr(tag));
}

static Str attribute(const DocsHtmlNode *node, const char *name) {
    return docs_html_node_attribute(node, str_from_cstr(name));
}

static const char *const SKIPPED_CLASSES[] = {
    "t-navbar", "t-example-live-link", "coliru-btn", "printfooter", "catlinks", "editsection",
    "mjax", "toc", "t-inheritance-diagram", "noprint", "t-dcl-sep", "t-sdsc-sep", nullptr,
};

/* The site's navigation, edit links, scripts and images. */
static bool is_skipped(const DocsHtmlNode *node) {
    return has_any_class(node, SKIPPED_CLASSES) || is_tag(node, "script") || is_tag(node, "style")
           || is_tag(node, "img") || str_equal(attribute(node, "id"), STR_LIT("toc"))
           || str_equal(attribute(node, "id"), STR_LIT("catlinks"));
}

static const char *const BLOCK_TAGS[] = {
    "p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "dl", "dd", "dt", "table", "pre",
    "blockquote", "center", "hr", nullptr,
};

static bool is_block(const DocsHtmlNode *node) {
    return is_one_of(node->tag, BLOCK_TAGS);
}

/* ------------------------------------------------------------------ spans */

static Str link_of(DocsMediawiki *wiki, const DocsHtmlNode *anchor) {
    Str href = attribute(anchor, "href");
    if (href.length == 0 || has_class(anchor, "new")) {     /* "new": a page not written yet */
        return STR_LIT("");
    }
    return wiki->link(wiki->context, wiki->arena, href);
}

static void push_span(Vec *out, Str text, DocsFormat format, Str link) {
    *(DocsSpan *)vec_push(out) = (DocsSpan){ text, format, link };
}

static void add_inline(DocsMediawiki *wiki, const DocsHtmlNode *node, Vec *out, DocsFormat format,
                       Str link);

static const char *const CODE_TAGS[] = { "code", "tt", "kbd", "samp", nullptr };
static const char *const CODE_CLASSES[] = { "t-c", "t-lc", "mw-geshi", "t-dsc-see-tt", nullptr };
static const char *const ITALIC_TAGS[] = { "i", "em", "var", "cite", nullptr };
static const char *const MARK_CLASSES[] = { "t-mark-rev", "t-mark", nullptr };

typedef struct {
    const DocsHtmlNode *node;
    Str link;
} NameLine;

/* One column of a t-dsc-member-div: the lines of its t-lines element, each with the column's
   link, or the column itself as one line with the link in effect. */
static Vec member_column(DocsMediawiki *wiki, const DocsHtmlNode *column, Str link) {
    Vec lines;
    vec_init(&lines, wiki->scratch, sizeof(NameLine));
    DocsHtmlNode *stacked = docs_html_find_first(column, docs_html_node_has_class,
                                                 STR_LIT("t-lines"));
    if (stacked == nullptr) {
        *(NameLine *)vec_push(&lines) = (NameLine){ column, link };
        return lines;
    }
    const DocsHtmlNode *anchor = column;
    if (!is_tag(column, "a")) {
        anchor = docs_html_find_first(column, docs_html_node_is, STR_LIT("a"));
    }
    Str own_link = anchor != nullptr ? link_of(wiki, anchor) : STR_LIT("");
    for (size_t i = 0; i < stacked->children.count; i++) {
        DocsHtmlNode *child = docs_html_node_child(stacked, i);
        if (!child->is_text) {
            *(NameLine *)vec_push(&lines) = (NameLine){ child, own_link };
        }
    }
    return lines;
}

/* The names column of a t-dsc row: the first div holds the names (one per line), the second
   the marks of each line ("(C11)"); each name in code, followed by its mark. */
static void add_member_names(DocsMediawiki *wiki, const DocsHtmlNode *node, Vec *out,
                             DocsFormat format, Str link) {
    Vec columns;
    vec_init(&columns, wiki->scratch, sizeof(Vec));
    for (size_t i = 0; i < node->children.count && columns.count < 2; i++) {
        DocsHtmlNode *child = docs_html_node_child(node, i);
        if (!child->is_text) {
            *(Vec *)vec_push(&columns) = member_column(wiki, child, link);
        }
    }
    if (columns.count == 0) {
        return;
    }
    const Vec *names = vec_at(&columns, 0);
    const Vec *marks = columns.count > 1 ? vec_at(&columns, 1) : nullptr;
    for (size_t i = 0; i < names->count; i++) {
        const NameLine *name = vec_at(names, i);
        if (i > 0) {
            push_span(out, DOCS_LINE_BREAK, format, link);
        }
        add_inline(wiki, name->node, out, DOCS_FORMAT_CODE, name->link);
        if (marks != nullptr && i < marks->count) {
            const NameLine *mark = vec_at(marks, i);
            Str text = docs_text_strip(docs_html_node_text(wiki->scratch, mark->node));
            if (text.length > 0) {
                push_span(out, str_format(wiki->arena, " %.*s", STR_PRINT(text)),
                          DOCS_FORMAT_PLAIN, STR_LIT(""));
            }
        }
    }
}

static bool ends_with_space_or_break(Str text) {
    return str_ends_with(text, STR_LIT(" ")) || str_ends_with(text, DOCS_LINE_BREAK)
           || str_ends_with(text, STR_LIT("\n"));
}

/* The spans of a node inside running text (_Conv.inline). */
static void add_inline(DocsMediawiki *wiki, const DocsHtmlNode *node, Vec *out, DocsFormat format,
                       Str link) {
    if (node->is_text) {
        push_span(out, node->text, format, link);
        return;
    }
    if (is_skipped(node)) {
        return;
    }
    if (is_tag(node, "br")) {
        push_span(out, DOCS_LINE_BREAK, format, link);
        return;
    }
    if (has_class(node, "t-dsc-member-div")) {
        add_member_names(wiki, node, out, format, link);
        return;
    }
    if (is_block(node)) {           /* a block inside text (a table cell): set apart by breaks */
        if (out->count > 0) {
            push_span(out, DOCS_LINE_BREAK, format, link);
        }
        for (size_t i = 0; i < node->children.count; i++) {
            add_inline(wiki, docs_html_node_child(node, i), out, format, link);
        }
        push_span(out, DOCS_LINE_BREAK, format, link);
        return;
    }

    DocsFormat inner = format;
    if (is_one_of(node->tag, CODE_TAGS) || has_any_class(node, CODE_CLASSES)) {
        inner = DOCS_FORMAT_CODE;
    } else if ((is_tag(node, "b") || is_tag(node, "strong")) && format != DOCS_FORMAT_CODE) {
        inner = DOCS_FORMAT_BOLD;
    } else if ((is_one_of(node->tag, ITALIC_TAGS) || has_class(node, "t-spar"))
               && format != DOCS_FORMAT_CODE) {
        inner = DOCS_FORMAT_ITALIC;
    }
    Str inner_link = is_tag(node, "a") ? link_of(wiki, node) : link;

    if (has_class(node, "t-lines")) {   /* names stacked one per line */
        bool first = true;
        for (size_t i = 0; i < node->children.count; i++) {
            DocsHtmlNode *child = docs_html_node_child(node, i);
            if (child->is_text) {
                continue;
            }
            if (!first) {
                push_span(out, DOCS_LINE_BREAK, inner, inner_link);
            }
            add_inline(wiki, child, out, inner, inner_link);
            first = false;
        }
        return;
    }
    if (has_any_class(node, MARK_CLASSES) && out->count > 0
        && !ends_with_space_or_break(((DocsSpan *)vec_at(out, out->count - 1))->text)) {
        push_span(out, STR_LIT(" "), DOCS_FORMAT_PLAIN, STR_LIT(""));
    }
    for (size_t i = 0; i < node->children.count; i++) {
        add_inline(wiki, docs_html_node_child(node, i), out, inner, inner_link);
    }
}

static Vec new_spans(Arena *arena) {
    Vec spans;
    vec_init(&spans, arena, sizeof(DocsSpan));
    return spans;
}

/* The normalized spans of everything inside an element. */
static Vec spans_of(DocsMediawiki *wiki, const DocsHtmlNode *node) {
    Vec raw = new_spans(wiki->scratch);
    for (size_t i = 0; i < node->children.count; i++) {
        add_inline(wiki, docs_html_node_child(node, i), &raw, DOCS_FORMAT_PLAIN, STR_LIT(""));
    }
    return docs_spans_normalize(wiki->arena, &raw);
}

/* ------------------------------------------------------------------ blocks */

static Vec *new_block_list(Arena *arena) {
    Vec *blocks = arena_alloc(arena, sizeof(Vec));
    vec_init(blocks, arena, sizeof(DocsBlock *));
    return blocks;
}

static void add_block(Vec *blocks, DocsBlock *block) {
    *(DocsBlock **)vec_push(blocks) = block;
}

static DocsBlock *last_block(const Vec *blocks) {
    return blocks->count > 0 ? *(DocsBlock **)vec_at(blocks, blocks->count - 1) : nullptr;
}

static void add_paragraph(DocsMediawiki *wiki, Vec *blocks, Vec spans) {
    DocsBlock *paragraph = docs_block_new(wiki->arena, DOCS_BLOCK_PARAGRAPH);
    paragraph->spans = spans;
    add_block(blocks, paragraph);
}

static void convert_block(DocsMediawiki *wiki, const DocsHtmlNode *node, Vec *out);

/* The blocks inside an element: text and inline elements are gathered into paragraphs
   between the block elements (_Conv.blocks). */
static Vec *blocks_of(DocsMediawiki *wiki, const DocsHtmlNode *node) {
    Vec *out = new_block_list(wiki->arena);
    Vec pending = new_spans(wiki->scratch);
    for (size_t i = 0; i <= node->children.count; i++) {
        DocsHtmlNode *child = i < node->children.count ? docs_html_node_child(node, i) : nullptr;
        if (child != nullptr && child->is_text) {
            push_span(&pending, child->text, DOCS_FORMAT_PLAIN, STR_LIT(""));
            continue;
        }
        if (child != nullptr && is_skipped(child)) {
            continue;
        }
        bool is_item_label = child != nullptr && is_tag(child, "span") && has_class(child, "t-li");
        if (child != nullptr && !is_block(child) && !is_item_label) {
            add_inline(wiki, child, &pending, DOCS_FORMAT_PLAIN, STR_LIT(""));
            continue;
        }
        if (pending.count > 0) {
            Vec spans = docs_spans_normalize(wiki->arena, &pending);
            if (spans.count > 0) {
                add_paragraph(wiki, out, spans);
            }
            pending = new_spans(wiki->scratch);
        }
        if (child != nullptr) {
            convert_block(wiki, child, out);
        }
    }
    return out;
}

static void add_list_item(DocsBlock *list, Vec *item) {
    *(Vec **)vec_push(&list->items) = item;
}

/* A <pre>: C when inside a source-c or source-cpp element, plain text otherwise. */
static void convert_code(DocsMediawiki *wiki, const DocsHtmlNode *node, Vec *out) {
    Str language = STR_LIT("text");
    for (const DocsHtmlNode *up = node; up != nullptr; up = up->parent) {
        if (has_class(up, "source-c") || has_class(up, "source-cpp")) {
            language = STR_LIT("c");
            break;
        }
        if (has_class(up, "source-text")) {
            break;
        }
    }
    Arena *scratch = wiki->scratch;
    Str raw = docs_html_node_text(scratch, node);
    raw = docs_text_replace(scratch, raw, STR_LIT("\r\n"), STR_LIT("\n"));
    raw = docs_text_replace(scratch, raw, STR_LIT("\u00a0"), STR_LIT(" "));
    StrBuilder lines;
    str_builder_init(&lines, wiki->arena);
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
    if (docs_text_is_blank(text)) {
        return;
    }
    DocsBlock *block = docs_block_new(wiki->arena, DOCS_BLOCK_CODE);
    block->language = language;
    block->text = text;
    add_block(out, block);
}

/* A numbered item of cppreference ("1)", "5-8)"): consecutive items make one list, and an
   item of level 2 or 3 goes into the list of the last item above it (_Conv.li). */
static void convert_numbered_item(DocsMediawiki *wiki, const DocsHtmlNode *node, Vec *out) {
    int level = has_class(node, "t-li1") ? 1 : has_class(node, "t-li2") ? 2 : 3;
    const DocsHtmlNode *label_node = nullptr;
    for (size_t i = 0; i < node->children.count && label_node == nullptr; i++) {
        DocsHtmlNode *child = docs_html_node_child(node, i);
        if (!child->is_text && has_class(child, "t-li")) {
            label_node = child;
        }
    }
    Str label = STR_LIT("");
    if (label_node != nullptr) {
        Str text = docs_html_node_text(wiki->scratch, label_node);
        label = str_copy(wiki->arena, docs_text_replace_spaces(wiki->scratch, text, STR_LIT("")));
    }
    /* The item without its label: a stand-in element whose children keep their real parents,
       so a <pre> inside still finds its source-c ancestor. */
    DocsHtmlNode rest = { .tag = STR_LIT("div") };
    vec_init(&rest.children, wiki->scratch, sizeof(DocsHtmlNode *));
    vec_init(&rest.attributes, wiki->scratch, sizeof(DocsHtmlAttribute));
    for (size_t i = 0; i < node->children.count; i++) {
        DocsHtmlNode *child = docs_html_node_child(node, i);
        if (child != label_node) {
            *(DocsHtmlNode **)vec_push(&rest.children) = child;
        }
    }
    Vec *item = blocks_of(wiki, &rest);
    if (item->count == 0) {
        return;
    }

    Vec *target = out;
    for (int depth = 1; depth < level; depth++) {
        DocsBlock *last = last_block(target);
        if (last == nullptr || last->kind != DOCS_BLOCK_LIST || !last->has_labels
            || last->items.count == 0) {
            break;
        }
        target = *(Vec **)vec_at(&last->items, last->items.count - 1);
    }
    DocsBlock *last = last_block(target);
    if (last != nullptr && last->kind == DOCS_BLOCK_LIST && last->has_labels && last->is_numbered) {
        add_list_item(last, item);
        *(Str *)vec_push(&last->labels) = label;
        return;
    }
    DocsBlock *list = docs_block_new(wiki->arena, DOCS_BLOCK_LIST);
    list->has_labels = true;
    list->is_numbered = true;
    add_list_item(list, item);
    *(Str *)vec_push(&list->labels) = label;
    add_block(target, list);
}

/* The rows of a table, looking inside tbody, thead and tfoot. */
static void collect_rows(const DocsHtmlNode *table, Vec *rows) {
    for (size_t i = 0; i < table->children.count; i++) {
        DocsHtmlNode *child = docs_html_node_child(table, i);
        if (is_tag(child, "tr")) {
            *(DocsHtmlNode **)vec_push(rows) = child;
        } else if (is_tag(child, "tbody") || is_tag(child, "thead") || is_tag(child, "tfoot")) {
            collect_rows(child, rows);
        }
    }
}

static Vec table_rows(DocsMediawiki *wiki, const DocsHtmlNode *table) {
    Vec rows;
    vec_init(&rows, wiki->scratch, sizeof(DocsHtmlNode *));
    collect_rows(table, &rows);
    return rows;
}

static Vec row_cells(DocsMediawiki *wiki, const DocsHtmlNode *row) {
    Vec cells;
    vec_init(&cells, wiki->scratch, sizeof(DocsHtmlNode *));
    for (size_t i = 0; i < row->children.count; i++) {
        DocsHtmlNode *child = docs_html_node_child(row, i);
        if (is_tag(child, "td") || is_tag(child, "th")) {
            *(DocsHtmlNode **)vec_push(&cells) = child;
        }
    }
    return cells;
}

static DocsHtmlNode *cell_at(const Vec *cells, size_t index) {
    return *(DocsHtmlNode **)vec_at(cells, index);
}

/* The stripped texts of cells from `first` on, the empty ones left out, joined by spaces. */
static Str joined_cell_texts(DocsMediawiki *wiki, const Vec *cells, size_t first) {
    StrBuilder out;
    str_builder_init(&out, wiki->arena);
    for (size_t i = first; i < cells->count; i++) {
        Str text = docs_text_strip(docs_html_node_text(wiki->scratch, cell_at(cells, i)));
        if (text.length == 0) {
            continue;
        }
        if (out.length > 0) {
            str_builder_append_char(&out, ' ');
        }
        str_builder_append(&out, text);
    }
    return str_builder_result(&out);
}

static void collect_syntax_words(DocsMediawiki *wiki, const DocsHtmlNode *table) {
    Vec rows = table_rows(wiki, table);
    for (size_t r = 0; r < rows.count; r++) {
        const DocsHtmlNode *row = *(DocsHtmlNode **)vec_at(&rows, r);
        Vec cells = row_cells(wiki, row);
        if (cells.count == 0 || !has_class(row, "t-sdsc")) {
            continue;
        }
        Vec bold;
        vec_init(&bold, wiki->scratch, sizeof(DocsHtmlNode *));
        docs_html_find_all(cell_at(&cells, 0), docs_html_node_is, STR_LIT("b"), &bold);
        for (size_t i = 0; i < bold.count; i++) {
            const DocsHtmlNode *word_node = *(DocsHtmlNode **)vec_at(&bold, i);
            Str word = docs_text_strip(docs_html_node_text(wiki->scratch, word_node));
            *(Str *)vec_push(&wiki->syntax_words) = str_copy(wiki->arena, word);
        }
    }
}

/* A revision table: each row's text, followed by its marks ("(since C99)") in italics. */
static void convert_revisions(DocsMediawiki *wiki, const DocsHtmlNode *table, Vec *out) {
    Vec rows = table_rows(wiki, table);
    for (size_t r = 0; r < rows.count; r++) {
        Vec cells = row_cells(wiki, *(DocsHtmlNode **)vec_at(&rows, r));
        if (cells.count == 0) {
            continue;
        }
        Vec *body = blocks_of(wiki, cell_at(&cells, 0));
        Str mark = joined_cell_texts(wiki, &cells, 1);
        if (mark.length > 0) {
            DocsBlock *last = last_block(body);
            if (last != nullptr && last->kind == DOCS_BLOCK_PARAGRAPH) {
                push_span(&last->spans, str_format(wiki->arena, " %.*s", STR_PRINT(mark)),
                          DOCS_FORMAT_ITALIC, STR_LIT(""));
            } else {
                Vec spans = new_spans(wiki->arena);
                push_span(&spans, mark, DOCS_FORMAT_ITALIC, STR_LIT(""));
                add_paragraph(wiki, body, spans);
            }
        }
        for (size_t i = 0; i < body->count; i++) {
            add_block(out, *(DocsBlock **)vec_at(body, i));
        }
    }
}

/* "(1)", "(2,3)", "(4-6)": the numbers of a declaration (^\(\d[\d,\- ]*\)$). */
static bool is_declaration_number(Str text) {
    if (text.length < 3 || text.data[0] != '(' || text.data[1] < '0' || text.data[1] > '9'
        || text.data[text.length - 1] != ')') {
        return false;
    }
    for (size_t i = 2; i + 1 < text.length; i++) {
        char c = text.data[i];
        if (!((c >= '0' && c <= '9') || c == ',' || c == '-' || c == ' ')) {
            return false;
        }
    }
    return true;
}

/* A declaration's text: each non-blank line with its white space collapsed and trimmed. */
static Str declaration_text(DocsMediawiki *wiki, const DocsHtmlNode *cell) {
    Arena *scratch = wiki->scratch;
    Str text = docs_html_node_text(scratch, cell);
    Str raw = docs_text_strip(docs_text_replace(scratch, text, STR_LIT("\u00a0"), STR_LIT(" ")));
    StrBuilder out;
    str_builder_init(&out, wiki->arena);
    size_t begin = 0;
    for (size_t at = 0; at <= raw.length; at++) {
        if (at < raw.length && raw.data[at] != '\n') {
            continue;
        }
        Str line = str_slice(raw, begin, at);
        begin = at + 1;
        if (docs_text_is_blank(line)) {
            continue;
        }
        if (out.length > 0) {
            str_builder_append_char(&out, '\n');
        }
        Str collapsed = docs_text_replace_spaces(scratch, line, STR_LIT(" "));
        str_builder_append(&out, docs_text_strip(collapsed));
    }
    return str_builder_result(&out);
}

static void emit_table(DocsMediawiki *wiki, Vec *rows, Vec *out) {
    if (rows->count == 0) {
        return;
    }
    DocsBlock *table = docs_block_new(wiki->arena, DOCS_BLOCK_TABLE);
    table->rows = *rows;
    add_block(out, table);
    vec_init(rows, wiki->arena, sizeof(Vec));
}

static Vec single_span_cell(DocsMediawiki *wiki, Str text, DocsFormat format) {
    Vec cell = new_spans(wiki->arena);
    if (text.length > 0) {
        push_span(&cell, text, format, STR_LIT(""));
    }
    return cell;
}

/* Declarations: "Defined in header" becomes a paragraph; each declaration a table row of
   [declaration, mark (since C99), number] (_Conv.dcl). */
static void convert_declarations(DocsMediawiki *wiki, const DocsHtmlNode *table, Vec *out) {
    Vec rows;
    vec_init(&rows, wiki->arena, sizeof(Vec));
    Str number = STR_LIT("");
    Vec trs = table_rows(wiki, table);
    for (size_t r = 0; r < trs.count; r++) {
        const DocsHtmlNode *row = *(DocsHtmlNode **)vec_at(&trs, r);
        Vec cells = row_cells(wiki, row);
        if (has_class(row, "t-dsc-header")) {
            emit_table(wiki, &rows, out);
            if (cells.count > 0) {
                Vec spans = spans_of(wiki, cell_at(&cells, 0));
                if (spans.count > 0) {
                    add_paragraph(wiki, out, spans);
                }
            }
            continue;
        }
        if (has_class(row, "t-dcl-rev-aux")) {
            number = joined_cell_texts(wiki, &cells, 0);
            continue;
        }
        if (!has_class(row, "t-dcl") || cells.count == 0) {
            continue;
        }
        Str declaration = declaration_text(wiki, cell_at(&cells, 0));
        if (declaration.length == 0) {
            continue;
        }
        *(Str *)vec_push(&wiki->declarations) = declaration;

        StrBuilder marks;
        StrBuilder numbers;
        str_builder_init(&marks, wiki->arena);
        str_builder_init(&numbers, wiki->arena);
        for (size_t i = 1; i < cells.count; i++) {
            Str text = docs_html_node_text(wiki->scratch, cell_at(&cells, i));
            Str collapsed = docs_text_replace_spaces(wiki->scratch, text, STR_LIT(" "));
            Str extra = docs_text_strip(collapsed);
            if (extra.length == 0) {
                continue;
            }
            StrBuilder *into = is_declaration_number(extra) ? &numbers : &marks;
            if (into->length > 0) {
                str_builder_append_char(into, ' ');
            }
            str_builder_append(into, extra);
        }
        Str row_number = numbers.length > 0 ? str_builder_result(&numbers) : number;

        Vec *cells_out = vec_push(&rows);
        vec_init(cells_out, wiki->arena, sizeof(Vec));
        *(Vec *)vec_push(cells_out) = single_span_cell(wiki, declaration, DOCS_FORMAT_CODE);
        Str mark = str_builder_result(&marks);
        *(Vec *)vec_push(cells_out) = single_span_cell(wiki, mark, DOCS_FORMAT_ITALIC);
        *(Vec *)vec_push(cells_out) = single_span_cell(wiki, row_number, DOCS_FORMAT_PLAIN);
        if (row->parent == nullptr || !has_class(row->parent, "t-dcl-rev")) {
            number = STR_LIT("");
        }
    }
    emit_table(wiki, &rows, out);
}

static const char *const SEPARATOR_ROWS[] = { "t-sdsc-sep", "t-dcl-sep", "t-dsc-sep", nullptr };
static const char *const NUMBERED_ITEM_CLASSES[] = { "t-li1", "t-li2", "t-li3", nullptr };
static const char *const HEADING_ROWS[] = {
    "t-dsc-header", "t-dsc-h1", "t-dsc-h2", "t-par-hitem", nullptr,
};

static bool is_dash(Str text) {
    return str_equal(text, STR_LIT("-")) || str_equal(text, STR_LIT("\u2212"));
}

static void set_format(Vec *spans, DocsFormat format, bool only_plain) {
    for (size_t i = 0; i < spans->count; i++) {
        DocsSpan *span = vec_at(spans, i);
        if (!only_plain || span->format == DOCS_FORMAT_PLAIN) {
            span->format = format;
        }
    }
}

/* Any other table: rows of cells of spans, with the cppreference row kinds (_Conv.table). */
static void convert_table(DocsMediawiki *wiki, const DocsHtmlNode *table, Vec *out) {
    if (has_class(table, "t-nv-begin")) {
        return;
    }
    if (has_class(table, "mainpagetable")) {
        Vec rows = table_rows(wiki, table);
        for (size_t r = 0; r < rows.count; r++) {
            Vec cells = row_cells(wiki, *(DocsHtmlNode **)vec_at(&rows, r));
            for (size_t c = 0; c < cells.count; c++) {
                Vec *blocks = blocks_of(wiki, cell_at(&cells, c));
                for (size_t i = 0; i < blocks->count; i++) {
                    add_block(out, *(DocsBlock **)vec_at(blocks, i));
                }
            }
        }
        return;
    }
    if (has_class(table, "t-dcl-begin")) {
        convert_declarations(wiki, table, out);
        return;
    }
    if (has_class(table, "t-sdsc-begin")) {
        collect_syntax_words(wiki, table);
    }
    if (has_class(table, "t-rev-begin")) {
        convert_revisions(wiki, table, out);
        return;
    }

    bool is_parameters = has_class(table, "t-par-begin");
    Vec rows;
    vec_init(&rows, wiki->arena, sizeof(Vec));
    bool has_header = false;
    Vec trs = table_rows(wiki, table);
    for (size_t r = 0; r < trs.count; r++) {
        const DocsHtmlNode *row = *(DocsHtmlNode **)vec_at(&trs, r);
        Vec cells = row_cells(wiki, row);
        if (cells.count == 0 || has_any_class(row, SEPARATOR_ROWS)) {
            continue;
        }
        if (is_parameters) {        /* the "-" column between a parameter and its meaning */
            Vec kept;
            vec_init(&kept, wiki->scratch, sizeof(DocsHtmlNode *));
            for (size_t c = 0; c < cells.count; c++) {
                Str text = docs_html_node_text(wiki->scratch, cell_at(&cells, c));
                if (!is_dash(docs_text_strip(text))) {
                    *(DocsHtmlNode **)vec_push(&kept) = cell_at(&cells, c);
                }
            }
            cells = kept;
        }
        Vec converted;
        vec_init(&converted, wiki->arena, sizeof(Vec));
        if (has_any_class(row, HEADING_ROWS)) {
            Vec spans = cells.count > 0 ? spans_of(wiki, cell_at(&cells, 0))
                                        : new_spans(wiki->arena);
            set_format(&spans, DOCS_FORMAT_BOLD, false);
            *(Vec *)vec_push(&converted) = spans;
        } else {
            for (size_t c = 0; c < cells.count; c++) {
                *(Vec *)vec_push(&converted) = spans_of(wiki, cell_at(&cells, c));
            }
            if (is_parameters && converted.count > 0 && has_class(row, "t-par")) {
                set_format(vec_at(&converted, 0), DOCS_FORMAT_CODE, true);
            }
        }
        while (converted.count > 1
               && ((Vec *)vec_at(&converted, converted.count - 1))->count == 0) {
            converted.count -= 1;
        }
        bool any = false;
        for (size_t c = 0; c < converted.count; c++) {
            any = any || ((Vec *)vec_at(&converted, c))->count > 0;
        }
        if (!any) {
            continue;
        }
        if (rows.count == 0) {
            bool all_headers = true;
            for (size_t c = 0; c < cells.count; c++) {
                all_headers = all_headers && is_tag(cell_at(&cells, c), "th");
            }
            has_header = all_headers;
        }
        *(Vec *)vec_push(&rows) = converted;
    }
    if (rows.count > 0) {
        DocsBlock *block = docs_block_new(wiki->arena, DOCS_BLOCK_TABLE);
        block->has_header = has_header;
        block->rows = rows;
        add_block(out, block);
    }
}

static void add_items_list(DocsMediawiki *wiki, const DocsHtmlNode *node, Vec *out,
                           bool is_definition_list) {
    DocsBlock *list = docs_block_new(wiki->arena, DOCS_BLOCK_LIST);
    list->is_ordered = is_tag(node, "ol");
    list->has_labels = is_definition_list;
    for (size_t i = 0; i < node->children.count; i++) {
        DocsHtmlNode *child = docs_html_node_child(node, i);
        bool is_item = is_definition_list ? is_tag(child, "dd") || is_tag(child, "dt")
                                          : is_tag(child, "li");
        if (!is_item) {
            continue;
        }
        Vec *item = blocks_of(wiki, child);
        if (item->count > 0) {
            add_list_item(list, item);
            if (is_definition_list) {
                *(Str *)vec_push(&list->labels) = STR_LIT("");
            }
        }
    }
    if (list->items.count > 0) {
        add_block(out, list);
    }
}

static int heading_level_of(Str tag) {
    if (tag.length == 2 && tag.data[0] == 'h' && tag.data[1] >= '1' && tag.data[1] <= '6') {
        return tag.data[1] - '0';
    }
    return 0;
}

/* A block element (_Conv.block). */
static void convert_block(DocsMediawiki *wiki, const DocsHtmlNode *node, Vec *out) {
    int level = heading_level_of(node->tag);
    if (level > 0) {
        const DocsHtmlNode *headline = docs_html_find_first(node, docs_html_node_has_class,
                                                            STR_LIT("mw-headline"));
        Str id = headline != nullptr ? attribute(headline, "id") : STR_LIT("");
        if (id.length == 0) {
            id = attribute(node, "id");
        }
        Vec spans = spans_of(wiki, headline != nullptr ? headline : node);
        if (spans.count > 0) {
            DocsBlock *heading = docs_block_new(wiki->arena, DOCS_BLOCK_HEADING);
            heading->level = level <= 3 ? 2 : 3;
            heading->id = str_copy(wiki->arena, id);
            heading->spans = spans;
            add_block(out, heading);
        }
        return;
    }
    if (is_tag(node, "pre")) {
        convert_code(wiki, node, out);
    } else if (is_tag(node, "hr")) {
        return;
    } else if (is_tag(node, "ul") || is_tag(node, "ol")) {
        add_items_list(wiki, node, out, false);
    } else if (is_tag(node, "dl")) {
        add_items_list(wiki, node, out, true);
    } else if (is_tag(node, "table")) {
        convert_table(wiki, node, out);
    } else if (is_tag(node, "div") && has_any_class(node, NUMBERED_ITEM_CLASSES)) {
        convert_numbered_item(wiki, node, out);
    } else if (is_tag(node, "p")) {
        Vec spans = spans_of(wiki, node);
        if (spans.count > 0) {
            add_paragraph(wiki, out, spans);
        }
    } else {                        /* div and the like: only its contents count */
        Vec *inner = blocks_of(wiki, node);
        for (size_t i = 0; i < inner->count; i++) {
            add_block(out, *(DocsBlock **)vec_at(inner, i));
        }
    }
}


void docs_mediawiki_init(DocsMediawiki *wiki, Arena *arena, Arena *scratch, void *context,
                         Str (*link)(void *context, Arena *arena, Str href)) {
    *wiki = (DocsMediawiki){ .arena = arena, .scratch = scratch, .context = context, .link = link };
    vec_init(&wiki->declarations, arena, sizeof(Str));
    vec_init(&wiki->syntax_words, arena, sizeof(Str));
}

Vec *docs_mediawiki_blocks(DocsMediawiki *wiki, const DocsHtmlNode *content) {
    return blocks_of(wiki, content);
}
