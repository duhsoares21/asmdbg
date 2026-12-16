/*
 * docs/markdown.c — Markdown into blocks. See markdown.h.
 *
 * Inline text is scanned left to right; at each position the forms are tried in the order of
 * the Python expression (code span, link, autolink, bold, italic, <br>, escape) and the first
 * that matches wins. Blocks are read line by line, each kind recognized by its first line.
 */
#include "docs/markdown.h"

#include <string.h>

#include "docs/text.h"

typedef struct {
    Arena *arena;
    const DocsMarkdownHooks *hooks;
} Reader;

static bool is_word(char c) {
    return str_is_word_char(c);
}

static bool char_at(Str text, size_t at, char c) {
    return at < text.length && text.data[at] == c;
}

static bool is_space_at(Str text, size_t at) {
    return at < text.length && docs_text_space_length(text, at) > 0;
}

static size_t skip_spaces(Str text, size_t at) {
    size_t length;
    while (at < text.length && (length = docs_text_space_length(text, at)) > 0) {
        at += length;
    }
    return at;
}

/* Where `needle` occurs first at or after `from`; text.length when it does not. */
static size_t find_from(Str text, size_t from, Str needle) {
    size_t found;
    if (from <= text.length && str_find(str_slice(text, from, text.length), needle, &found)) {
        return from + found;
    }
    return text.length;
}

static Str link_target(const Reader *reader, Str href) {
    const DocsMarkdownHooks *hooks = reader->hooks;
    if (hooks == nullptr || hooks->link == nullptr) {
        return href;
    }
    return hooks->link(hooks->context, reader->arena, href);
}

/* ------------------------------------------------------------------ inline */

static void add_inline(const Reader *reader, Vec *spans, Str text, DocsFormat format, Str href);

static void add_span(Vec *spans, Str text, DocsFormat format, Str link) {
    *(DocsSpan *)vec_push(spans) = (DocsSpan){ text, format, link };
}

static DocsFormat emphasis(DocsFormat outer, DocsFormat wanted) {
    return outer == DOCS_FORMAT_CODE ? outer : wanted;
}

typedef struct {
    size_t text_end;            /* the ']' closing the link text */
    Str href;
    size_t end;                 /* past the ')' */
} LinkMatch;

/* "(href)" or "(href "title")" right after the ']' at `close`. */
static bool link_destination(Str text, size_t close, LinkMatch *match) {
    size_t at = close + 1;
    if (!char_at(text, at, '(')) {
        return false;
    }
    size_t start = at + 1;
    size_t end = start;
    while (end < text.length && text.data[end] != ')' && !is_space_at(text, end)) {
        end += 1;
    }
    if (end == start) {
        return false;
    }
    at = end;
    if (is_space_at(text, at)) {
        at = skip_spaces(text, at);
        if (!char_at(text, at, '"')) {
            return false;
        }
        at = find_from(text, at + 1, STR_LIT("\""));
        if (at == text.length) {
            return false;
        }
        at += 1;
    }
    if (!char_at(text, at, ')')) {
        return false;
    }
    *match = (LinkMatch){ close, str_slice(text, start, end), at + 1 };
    return true;
}

/* The link text from `at` on: characters other than ']' and code spans "`...`" (which may
   hold a ']'), at least one of them, then the destination. A backtick is first read as the
   start of a code span and, when nothing fits after it, as a plain character: the order in
   which the Python expression backtracked. `failed` remembers positions known not to lead to
   a match, which keeps unclosed backticks from making the search exponential. */
static bool link_text_from(Str text, size_t at, bool has_item, bool *failed, LinkMatch *match) {
    while (at < text.length) {
        char c = text.data[at];
        if (c == ']') {
            return has_item && link_destination(text, at, match);
        }
        if (c == '`') {
            size_t close = find_from(text, at + 1, STR_LIT("`"));
            if (close < text.length && !failed[close + 1]) {
                if (link_text_from(text, close + 1, true, failed, match)) {
                    return true;
                }
                failed[close + 1] = true;
            }
        }
        at += 1;
        has_item = true;
    }
    return false;
}

static bool link_at(Arena *arena, Str text, size_t open, LinkMatch *match) {
    bool *failed = arena_alloc(arena, text.length + 2);
    memset(failed, 0, text.length + 2);
    return link_text_from(text, open + 1, false, failed, match);
}

/* "`code`": the longest run of backticks that is closed by the same run later. */
static bool code_span_at(Str text, size_t at, Str *code, size_t *end) {
    size_t run = 0;
    while (char_at(text, at + run, '`')) {
        run += 1;
    }
    for (size_t length = run; length > 0; length--) {
        Str fence = str_slice(text, at, at + length);
        size_t close = find_from(text, at + length + 1, fence);
        if (close < text.length) {
            *code = str_slice(text, at + length, close);
            if (length > 1) {
                while (code->length > 0 && code->data[0] == ' ') {
                    *code = str_slice(*code, 1, code->length);
                }
                while (code->length > 0 && code->data[code->length - 1] == ' ') {
                    *code = str_slice(*code, 0, code->length - 1);
                }
            }
            *end = close + length;
            return true;
        }
    }
    return false;
}

/* "<https://...>". */
static bool autolink_at(Str text, size_t at, Str *address, size_t *end) {
    Str rest = str_slice(text, at + 1, text.length);
    size_t scheme = str_starts_with(rest, STR_LIT("http://"))    ? 7
                    : str_starts_with(rest, STR_LIT("https://")) ? 8
                                                                 : 0;
    if (scheme == 0) {
        return false;
    }
    size_t start = at + 1;
    size_t close = start + scheme;
    while (close < text.length && text.data[close] != '>' && !is_space_at(text, close)) {
        close += 1;
    }
    if (close == start + scheme || !char_at(text, close, '>')) {
        return false;
    }
    *address = str_slice(text, start, close);
    *end = close + 1;
    return true;
}

/* "**bold**" or "__bold__": the first closing pair after at least one character. */
static bool bold_at(Str text, size_t at, Str *inner, size_t *end) {
    char mark = text.data[at];
    Str pair = mark == '*' ? STR_LIT("**") : STR_LIT("__");
    if (!char_at(text, at + 1, mark) || at + 2 >= text.length
        || (mark == '_' && text.data[at + 2] == '_')) {
        return false;
    }
    size_t close = find_from(text, at + 3, pair);
    if (close == text.length) {
        return false;
    }
    *inner = str_slice(text, at + 2, close);
    *end = close + 2;
    return true;
}

/* "*italic*" or "_italic_": not right after a word character (nor after '*' for '*'), not
   starting with white space, closed by the next mark when no word character follows it. */
static bool italic_at(Str text, size_t at, Str *inner, size_t *end) {
    char mark = text.data[at];
    if (at > 0 && (is_word(text.data[at - 1]) || (mark == '*' && text.data[at - 1] == '*'))) {
        return false;
    }
    if (at + 1 >= text.length || text.data[at + 1] == mark || is_space_at(text, at + 1)) {
        return false;
    }
    size_t close = find_from(text, at + 2, mark == '*' ? STR_LIT("*") : STR_LIT("_"));
    if (close == text.length || (close + 1 < text.length && is_word(text.data[close + 1]))) {
        return false;
    }
    *inner = str_slice(text, at + 1, close);
    *end = close + 1;
    return true;
}

/* "<br>", "<br/>", "<br />". */
static bool line_break_at(Str text, size_t at, size_t *end) {
    if (!str_starts_with(str_slice(text, at, text.length), STR_LIT("<br"))) {
        return false;
    }
    size_t close = skip_spaces(text, at + 3);
    if (char_at(text, close, '/')) {
        close += 1;
    }
    if (!char_at(text, close, '>')) {
        return false;
    }
    *end = close + 1;
    return true;
}

static bool is_escapable(char c) {
    return c != '\0' && strchr("\\`*_{}[]()#+-.!<>|", c) != nullptr;
}

typedef enum : uint8_t {
    FORM_CODE,
    FORM_LINK,
    FORM_AUTOLINK,
    FORM_BOLD,
    FORM_ITALIC,
    FORM_LINE_BREAK,
    FORM_ESCAPE,
} FormKind;

typedef struct {
    FormKind kind;
    Str inner;                  /* the text inside the marks */
    Str href;                   /* link: its destination as written */
    size_t end;
} Form;

/* The inline form that starts at `at`, tried in the Python expression's order; false when
   none does. */
static bool form_at(Arena *arena, Str text, size_t at, Form *form) {
    char c = text.data[at];
    LinkMatch link;
    if (c == '`' && code_span_at(text, at, &form->inner, &form->end)) {
        form->kind = FORM_CODE;
    } else if (c == '[' && link_at(arena, text, at, &link)) {
        *form = (Form){ FORM_LINK, str_slice(text, at + 1, link.text_end), link.href, link.end };
    } else if (c == '<' && autolink_at(text, at, &form->inner, &form->end)) {
        form->kind = FORM_AUTOLINK;
    } else if ((c == '*' || c == '_') && bold_at(text, at, &form->inner, &form->end)) {
        form->kind = FORM_BOLD;
    } else if ((c == '*' || c == '_') && italic_at(text, at, &form->inner, &form->end)) {
        form->kind = FORM_ITALIC;
    } else if (c == '<' && line_break_at(text, at, &form->end)) {
        form->kind = FORM_LINE_BREAK;
    } else if (c == '\\' && at + 1 < text.length && is_escapable(text.data[at + 1])) {
        *form = (Form){ FORM_ESCAPE, str_slice(text, at + 1, at + 2), STR_LIT(""), at + 2 };
    } else {
        return false;
    }
    return true;
}

static void add_form(const Reader *reader, Vec *spans, const Form *form, DocsFormat format,
                     Str href) {
    switch (form->kind) {
    case FORM_CODE:
        add_span(spans, form->inner, DOCS_FORMAT_CODE, href);
        break;
    case FORM_LINK:
        add_inline(reader, spans, form->inner, format, link_target(reader, form->href));
        break;
    case FORM_AUTOLINK:
        add_span(spans, form->inner, format, form->inner);
        break;
    case FORM_BOLD:
        add_inline(reader, spans, form->inner, emphasis(format, DOCS_FORMAT_BOLD), href);
        break;
    case FORM_ITALIC:
        add_inline(reader, spans, form->inner, emphasis(format, DOCS_FORMAT_ITALIC), href);
        break;
    case FORM_LINE_BREAK:
        add_span(spans, DOCS_LINE_BREAK, format, href);
        break;
    case FORM_ESCAPE:
        add_span(spans, form->inner, format, href);
        break;
    }
}

static void add_inline(const Reader *reader, Vec *spans, Str text, DocsFormat format, Str href) {
    size_t plain = 0;
    size_t at = 0;
    while (at < text.length) {
        Form form;
        if (!form_at(reader->arena, text, at, &form)) {
            at += 1;
            continue;
        }
        if (at > plain) {
            add_span(spans, str_slice(text, plain, at), format, href);
        }
        add_form(reader, spans, &form, format, href);
        plain = at = form.end;
    }
    if (plain < text.length) {
        add_span(spans, str_slice(text, plain, text.length), format, href);
    }
}

static Vec spans_of(const Reader *reader, Str text) {
    Vec raw;
    vec_init(&raw, reader->arena, sizeof(DocsSpan));
    add_inline(reader, &raw, text, DOCS_FORMAT_PLAIN, STR_LIT(""));
    return docs_spans_normalize(reader->arena, &raw);
}

Vec docs_markdown_spans(Arena *arena, Str text, const DocsMarkdownHooks *hooks) {
    Reader reader = { arena, hooks };
    return spans_of(&reader, text);
}

/* ------------------------------------------------------------------ lines */

static Str line_at(const Vec *lines, size_t index) {
    return *(Str *)vec_at(lines, index);
}

/* Python's len(line) - len(line.lstrip()): leading white space, in characters. */
static size_t indentation(Str line) {
    size_t count = 0;
    size_t at = 0;
    size_t length;
    while (at < line.length && (length = docs_text_space_length(line, at)) > 0) {
        at += length;
        count += 1;
    }
    return count;
}

/* The byte offset of character `count` (Python's line[count:]); the end when it is shorter. */
static size_t character_offset(Str line, size_t count) {
    size_t at = 0;
    while (count > 0 && at < line.length) {
        at += 1;
        while (at < line.length && ((uint8_t)line.data[at] & 0xC0) == 0x80) {
            at += 1;
        }
        count -= 1;
    }
    return at;
}

/* A list item's marker after optional white space: "-", "*", "+", "12." or "3)", then white
   space. Gives where the marker starts, whether it is a number, and where the item's text
   starts (after all the white space). */
typedef struct {
    size_t marker;
    bool is_number;
    size_t text;
} ListMarker;

static bool list_marker(Str line, ListMarker *found) {
    size_t at = skip_spaces(line, 0);
    size_t marker = at;
    if (at < line.length && line.data[at] != '\0' && strchr("-*+", line.data[at]) != nullptr) {
        at += 1;
    } else {
        while (at < line.length && line.data[at] >= '0' && line.data[at] <= '9') {
            at += 1;
        }
        if (at == marker || !(char_at(line, at, '.') || char_at(line, at, ')'))) {
            return false;
        }
        at += 1;
    }
    if (!is_space_at(line, at)) {
        return false;
    }
    *found = (ListMarker){ marker, line.data[marker] >= '0' && line.data[marker] <= '9',
                           skip_spaces(line, at) };
    return true;
}

/* A run of at least three backticks or tildes after optional white space: a code fence. */
static bool code_fence(Str line, Str *fence, size_t *after) {
    size_t start = skip_spaces(line, 0);
    size_t end = start;
    while (end < line.length && (line.data[end] == '`' || line.data[end] == '~')
           && line.data[end] == line.data[start]) {
        end += 1;
    }
    if (end - start < 3) {
        return false;
    }
    *fence = str_slice(line, start, end);
    *after = end;
    return true;
}

/* "## Title ##": 1 to 6 '#', white space, the title; trailing white space and '#' go.
   `text` must be stripped. */
static bool heading(Str text, int *level, Str *title) {
    size_t hashes = 0;
    while (char_at(text, hashes, '#')) {
        hashes += 1;
    }
    if (hashes == 0 || hashes > 6 || !is_space_at(text, hashes)) {
        return false;
    }
    size_t start = skip_spaces(text, hashes);
    size_t end = text.length;
    Str rest = str_slice(text, start, end);
    rest = docs_text_rstrip(rest);
    while (rest.length > 0 && rest.data[rest.length - 1] == '#') {
        rest.length -= 1;
    }
    *title = docs_text_rstrip(rest);
    *level = (int)hashes;
    return true;
}

static bool is_rule(Str text) {
    if (text.length < 3 || strchr("-*_", text.data[0]) == nullptr) {
        return false;
    }
    for (size_t i = 1; i < text.length; i++) {
        if (text.data[i] != text.data[0]) {
            return false;
        }
    }
    return true;
}

/* Whether `line` starts a block other than a paragraph, ending the paragraph before it. */
static bool starts_other_block(Str line) {
    size_t at = skip_spaces(line, 0);
    Str rest = str_slice(line, at, line.length);
    size_t hashes = 0;
    while (char_at(rest, hashes, '#')) {
        hashes += 1;
    }
    ListMarker marker;
    return str_starts_with(rest, STR_LIT("```")) || str_starts_with(rest, STR_LIT("~~~"))
           || (hashes >= 1 && hashes <= 6 && is_space_at(rest, hashes)) || char_at(rest, 0, '|')
           || list_marker(line, &marker) || char_at(rest, 0, '>');
}

/* "Code Examples" -> "code-examples": marks and brackets dropped, lower case, every run of
   characters other than word characters made one '-', no '-' at the ends. */
static Str anchor_of(Arena *arena, Str text) {
    StrBuilder kept;
    str_builder_init(&kept, arena);
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] == '\0' || strchr("`*[]()", text.data[i]) == nullptr) {
            str_builder_append_char(&kept, text.data[i]);
        }
    }
    Str lower = str_lower(arena, docs_text_strip(str_builder_result(&kept)));
    StrBuilder out;
    str_builder_init(&out, arena);
    for (size_t i = 0; i < lower.length; i++) {
        if (is_word(lower.data[i])) {
            str_builder_append_char(&out, lower.data[i]);
        } else if (i == 0 || is_word(lower.data[i - 1])) {
            str_builder_append_char(&out, '-');
        }
    }
    Str anchor = str_builder_result(&out);
    while (anchor.length > 0 && anchor.data[0] == '-') {
        anchor = str_slice(anchor, 1, anchor.length);
    }
    while (anchor.length > 0 && anchor.data[anchor.length - 1] == '-') {
        anchor.length -= 1;
    }
    return anchor;
}

/* ------------------------------------------------------------------ blocks */

static Vec blocks_of(const Reader *reader, const Vec *lines);

static void add_block(Vec *blocks, DocsBlock *block) {
    *(DocsBlock **)vec_push(blocks) = block;
}

static const char *code_language(Str language) {
    static const char *const C_NAMES[] = { "c", "cpp", "c++", "h" };
    static const char *const SHELL_NAMES[] = { "sh", "bash", "shell", "console", "cmd", "bat" };
    for (size_t i = 0; i < sizeof C_NAMES / sizeof C_NAMES[0]; i++) {
        if (str_equal(language, str_from_cstr(C_NAMES[i]))) {
            return "c";
        }
    }
    for (size_t i = 0; i < sizeof SHELL_NAMES / sizeof SHELL_NAMES[0]; i++) {
        if (str_equal(language, str_from_cstr(SHELL_NAMES[i]))) {
            return "shell";
        }
    }
    return "text";
}

/* A fenced code block from line `*index`; moves past the closing fence. */
static void read_code(const Reader *reader, const Vec *lines, size_t *index, size_t end, Vec *out) {
    Arena *arena = reader->arena;
    Str fence = STR_LIT("```");
    size_t after = 0;
    Str first = line_at(lines, *index);
    (void)code_fence(first, &fence, &after);
    size_t language_start = skip_spaces(first, after);
    size_t language_end = language_start;
    while (language_end < first.length
           && (is_word(first.data[language_end]) || first.data[language_end] == '+'
               || first.data[language_end] == '-')) {
        language_end += 1;
    }
    Str language = str_lower(arena, str_slice(first, language_start, language_end));
    StrBuilder text;
    str_builder_init(&text, arena);
    size_t i = *index + 1;
    for (; i < end && !str_starts_with(docs_text_strip(line_at(lines, i)), fence); i++) {
        if (i > *index + 1) {
            str_builder_append_char(&text, '\n');
        }
        str_builder_append(&text, docs_text_rstrip(line_at(lines, i)));
    }
    *index = i + 1;
    Str body = str_builder_result(&text);
    while (body.length > 0 && body.data[0] == '\n') {
        body = str_slice(body, 1, body.length);
    }
    while (body.length > 0 && body.data[body.length - 1] == '\n') {
        body.length -= 1;
    }
    if (!docs_text_is_blank(body)) {
        DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_CODE);
        block->language = str_from_cstr(code_language(language));
        block->text = body;
        add_block(out, block);
    }
}

static void read_heading(const Reader *reader, int level, Str title, Vec *out) {
    Arena *arena = reader->arena;
    Vec spans = spans_of(reader, title);
    if (level == 6) {
        /* "(This function is part of SDL_ttf...)": an italic note, not a heading. */
        DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
        for (size_t i = 0; i < spans.count; i++) {
            DocsSpan span = *(DocsSpan *)vec_at(&spans, i);
            span.format = DOCS_FORMAT_ITALIC;
            *(DocsSpan *)vec_push(&block->spans) = span;
        }
        add_block(out, block);
        return;
    }
    DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_HEADING);
    block->level = level <= 2 ? level : 3;
    block->id = anchor_of(arena, title);
    block->spans = spans;
    add_block(out, block);
}

/* Python's _split_row: the cells of "| a | `b|c` | d \| e |". */
static Vec split_row(Arena *arena, Str row) {
    row = docs_text_strip(row);
    if (char_at(row, 0, '|')) {
        row = str_slice(row, 1, row.length);
    }
    if (str_ends_with(row, STR_LIT("|")) && !str_ends_with(row, STR_LIT("\\|"))) {
        row.length -= 1;
    }
    Vec cells;
    vec_init(&cells, arena, sizeof(Str));
    StrBuilder cell;
    str_builder_init(&cell, arena);
    bool is_code = false;
    for (size_t i = 0; i < row.length; i++) {
        char c = row.data[i];
        if (c == '\\' && i + 1 < row.length && row.data[i + 1] == '|') {
            str_builder_append_char(&cell, '|');
            i += 1;
            continue;
        }
        if (c == '`') {
            is_code = !is_code;
        }
        if (c == '|' && !is_code) {
            *(Str *)vec_push(&cells) = docs_text_strip(str_builder_result(&cell));
            str_builder_init(&cell, arena);
        } else {
            str_builder_append_char(&cell, c);
        }
    }
    *(Str *)vec_push(&cells) = docs_text_strip(str_builder_result(&cell));
    return cells;
}

/* "---", ":--:": the line under a table's header. */
static bool is_alignment_cell(Str cell) {
    size_t start = char_at(cell, 0, ':') ? 1 : 0;
    size_t end = cell.length;
    if (end > start && cell.data[end - 1] == ':') {
        end -= 1;
    }
    if (end < start + 2) {
        return false;
    }
    for (size_t i = start; i < end; i++) {
        if (cell.data[i] != '-') {
            return false;
        }
    }
    return true;
}

static DocsBlock *read_table(const Reader *reader, const Vec *rows) {
    Arena *arena = reader->arena;
    Vec cells;                  /* Vec of Str per row */
    vec_init(&cells, arena, sizeof(Vec));
    for (size_t i = 0; i < rows->count; i++) {
        *(Vec *)vec_push(&cells) = split_row(arena, line_at(rows, i));
    }
    DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_TABLE);
    size_t first = 0;
    bool has_header_row = false;
    if (cells.count >= 2) {
        const Vec *rule = vec_at(&cells, 1);
        bool is_rule_row = true;
        for (size_t i = 0; i < rule->count; i++) {
            Str cell = *(Str *)vec_at(rule, i);
            is_rule_row = is_rule_row && (cell.length == 0 || is_alignment_cell(cell));
        }
        if (is_rule_row) {
            const Vec *head = vec_at(&cells, 0);
            for (size_t i = 0; i < head->count; i++) {
                has_header_row = has_header_row || ((Str *)vec_at(head, i))->length > 0;
            }
            first = 2;
        }
    }
    block->has_header = has_header_row;
    for (size_t r = has_header_row ? 0 : first; r < cells.count; r++) {
        if (r == 1 && first == 2) {
            continue;
        }
        const Vec *row = vec_at(&cells, r);
        Vec spans_row;
        vec_init(&spans_row, arena, sizeof(Vec));
        bool has_text = false;
        for (size_t c = 0; c < row->count; c++) {
            Vec spans = spans_of(reader, *(Str *)vec_at(row, c));
            has_text = has_text || spans.count > 0;
            *(Vec *)vec_push(&spans_row) = spans;
        }
        if (has_text) {
            *(Vec *)vec_push(&block->rows) = spans_row;
        }
    }
    return block;
}

/* A marker at the list's own indentation but of the other kind (numbered in a bulleted
   list or the reverse): it starts a new list. */
static bool is_other_kind(Str line, size_t base, bool is_ordered) {
    ListMarker marker;
    return list_marker(line, &marker) && indentation(line) == base
        && marker.is_number != is_ordered;
}

/* Where the list starting at line `start` ends: blank lines stay inside while the next text
   is indented deeper or is another item; a line indented less, an item of the other kind, or
   unindented text after a blank line ends it. */
static size_t list_end(const Vec *lines, size_t start, size_t end, size_t base, bool is_ordered) {
    size_t i = start + 1;
    while (i < end) {
        Str line = line_at(lines, i);
        ListMarker marker;
        if (docs_text_is_blank(line)) {
            size_t next = i + 1;
            while (next < end && docs_text_is_blank(line_at(lines, next))) {
                next += 1;
            }
            if (next == end) {
                break;
            }
            Str following = line_at(lines, next);
            size_t indent = indentation(following);
            bool continues = indent > base || (list_marker(following, &marker) && indent >= base);
            if (continues && !is_other_kind(following, base, is_ordered)) {
                i += 1;
                continue;
            }
            break;
        }
        size_t indent = indentation(line);
        if (indent < base || is_other_kind(line, base, is_ordered)
            || (indent == base && !list_marker(line, &marker)
                && docs_text_is_blank(line_at(lines, i - 1)))) {
            break;
        }
        i += 1;
    }
    return i;
}

/* The items of a list: a marker at most one column deeper than the list's starts an item;
   other lines join the current item, without the list's indentation and the marker's two
   columns when those are blank. */
static DocsBlock *read_list(const Reader *reader, const Vec *lines, size_t start, size_t end,
                            size_t base) {
    Arena *arena = reader->arena;
    ListMarker marker;
    bool is_ordered = list_marker(line_at(lines, start), &marker) && marker.is_number;
    Vec items;                  /* Vec of Str per item */
    vec_init(&items, arena, sizeof(Vec));
    for (size_t i = start; i < end; i++) {
        Str line = line_at(lines, i);
        if (list_marker(line, &marker) && indentation(line) <= base + 1) {
            Vec *item = vec_push(&items);
            vec_init(item, arena, sizeof(Str));
            *(Str *)vec_push(item) = str_slice(line, marker.text, line.length);
        } else if (items.count > 0) {
            size_t cut = character_offset(line, base + 2);
            bool is_indented = docs_text_is_blank(str_slice(line, 0, cut));
            Str text = is_indented ? str_slice(line, cut, line.length) : docs_text_strip(line);
            *(Str *)vec_push(vec_at(&items, items.count - 1)) = text;
        }
    }
    DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_LIST);
    block->is_ordered = is_ordered;
    for (size_t i = 0; i < items.count; i++) {
        const Vec *item = vec_at(&items, i);
        Vec *blocks = arena_alloc(arena, sizeof(Vec));
        *blocks = blocks_of(reader, item);
        *(Vec **)vec_push(&block->items) = blocks;
    }
    return block;
}

/* "> text" lines: their blocks, indented in a list item without a marker. */
static void read_quote(const Reader *reader, const Vec *quote, Vec *out) {
    Arena *arena = reader->arena;
    Vec inner = blocks_of(reader, quote);
    if (inner.count == 0) {
        return;
    }
    DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_LIST);
    Vec *item = arena_alloc(arena, sizeof(Vec));
    *item = inner;
    *(Vec **)vec_push(&block->items) = item;
    block->has_labels = true;
    *(Str *)vec_push(&block->labels) = STR_LIT("");
    add_block(out, block);
}

/* The line without its quote mark: white space, '>' and one white space character. */
static Str unquote(Str line) {
    size_t at = skip_spaces(line, 0) + 1;
    if (is_space_at(line, at)) {
        at += docs_text_space_length(line, at);
    }
    return str_slice(line, at, line.length);
}

static Vec blocks_of(const Reader *reader, const Vec *lines) {
    Arena *arena = reader->arena;
    Vec out;
    vec_init(&out, arena, sizeof(DocsBlock *));
    size_t end = lines->count;
    size_t i = 0;
    while (i < end) {
        Str line = line_at(lines, i);
        Str text = docs_text_strip(line);
        Str fence;
        size_t after;
        int level;
        Str title;
        ListMarker marker;
        if (text.length == 0) {
            i += 1;
        } else if (code_fence(line, &fence, &after)) {
            read_code(reader, lines, &i, end, &out);
        } else if (heading(text, &level, &title)) {
            read_heading(reader, level, title, &out);
            i += 1;
        } else if (is_rule(text)) {
            i += 1;
        } else if (char_at(text, 0, '|')) {
            Vec rows;
            vec_init(&rows, arena, sizeof(Str));
            for (; i < end && char_at(docs_text_strip(line_at(lines, i)), 0, '|'); i++) {
                *(Str *)vec_push(&rows) = docs_text_strip(line_at(lines, i));
            }
            add_block(&out, read_table(reader, &rows));
        } else if (list_marker(line, &marker)) {
            size_t base = indentation(line);
            size_t stop = list_end(lines, i, end, base, marker.is_number);
            add_block(&out, read_list(reader, lines, i, stop, base));
            i = stop;
        } else if (char_at(text, 0, '>')) {
            Vec quote;
            vec_init(&quote, arena, sizeof(Str));
            for (; i < end && char_at(docs_text_strip(line_at(lines, i)), 0, '>'); i++) {
                *(Str *)vec_push(&quote) = unquote(line_at(lines, i));
            }
            read_quote(reader, &quote, &out);
        } else {
            StrBuilder paragraph;
            str_builder_init(&paragraph, arena);
            size_t first = i;
            for (; i < end && !docs_text_is_blank(line_at(lines, i))
                   && !starts_other_block(line_at(lines, i));
                 i++) {
                if (i > first) {
                    str_builder_append_char(&paragraph, ' ');
                }
                str_builder_append(&paragraph, docs_text_strip(line_at(lines, i)));
            }
            if (i == first) {
                i += 1;         /* the Python version looped forever here; never in the wiki */
            }
            Vec spans = spans_of(reader, str_builder_result(&paragraph));
            if (spans.count > 0) {
                DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
                block->spans = spans;
                add_block(&out, block);
            }
        }
    }
    return out;
}

Vec docs_markdown_blocks(Arena *arena, const Vec *lines, const DocsMarkdownHooks *hooks) {
    Reader reader = { arena, hooks };
    return blocks_of(&reader, lines);
}
