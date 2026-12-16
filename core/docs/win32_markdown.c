/*
 * docs/win32_markdown.c — Learn's Markdown into HTML. See win32_markdown.h.
 *
 * Each regular expression of win32docs.py became a scanning function named after what it
 * found; where an expression could backtrack, the comment says why the scan gives the same
 * answer. Blocks are read line by line in the order the Python loop tried them: fence,
 * heading, table, quote, list, blank line, a line that starts with a block tag, paragraph.
 */
#include "docs/win32_markdown.h"

#include <string.h>

#include "base/vec.h"
#include "docs/markdown.h"
#include "docs/text.h"
#include "docs/unicode61.h"

static bool char_at(Str text, size_t at, char c) {
    return at < text.length && text.data[at] == c;
}

static size_t find_from(Str text, size_t from, Str needle) {
    size_t at;
    if (from <= text.length && str_find(str_slice(text, from, text.length), needle, &at)) {
        return from + at;
    }
    return text.length;
}

static bool is_space_at(Str text, size_t at) {
    return docs_text_space_length(text, at) > 0;
}

static size_t skip_spaces(Str text, size_t at) {
    size_t length;
    while ((length = docs_text_space_length(text, at)) > 0) {
        at += length;
    }
    return at;
}

/* Python's \w for one code point: letters, digits and '_'. Outside ASCII everything counts
   except white space and the punctuation of the Latin-1 and General Punctuation blocks, which
   is all these pages hold (the no-break space and an en dash). */
static bool is_word_code(uint32_t code) {
    if (code < 0x80) {
        uint32_t lower = code | 0x20;
        return code == '_' || (code >= '0' && code <= '9') || (lower >= 'a' && lower <= 'z');
    }
    if (docs_text_is_space(code) || (code >= 0x2000 && code <= 0x206F)) {
        return false;
    }
    if (code <= 0xBF) {
        static const char NUMERIC_OR_LETTER[] = "\xAA\xB2\xB3\xB5\xB9\xBA\xBC\xBD\xBE";
        return code >= 0xA0 && strchr(NUMERIC_OR_LETTER, (int)code) != nullptr;
    }
    return code != 0xD7 && code != 0xF7;
}

static bool is_word_at(Str text, size_t at) {
    return at < text.length && is_word_code(docs_read_utf8(text, &at));
}

static bool is_word_before(Str text, size_t at) {
    if (at == 0) {
        return false;
    }
    size_t start = at - 1;
    while (start > 0 && ((unsigned char)text.data[start] & 0xC0) == 0x80) {
        start -= 1;
    }
    return is_word_code(docs_read_utf8(text, &start));
}

static size_t word_end(Str text, size_t at) {
    while (at < text.length && is_word_at(text, at)) {
        docs_read_utf8(text, &at);
    }
    return at;
}

static void append_escaped(StrBuilder *out, Str text) {
    for (size_t i = 0; i < text.length; i++) {
        switch (text.data[i]) {
        case '&': str_builder_append(out, STR_LIT("&amp;")); break;
        case '<': str_builder_append(out, STR_LIT("&lt;")); break;
        case '>': str_builder_append(out, STR_LIT("&gt;")); break;
        case '"': str_builder_append(out, STR_LIT("&quot;")); break;
        case '\'': str_builder_append(out, STR_LIT("&#x27;")); break;
        default: str_builder_append_char(out, text.data[i]); break;
        }
    }
}

Str docs_win32_markdown_escape(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    append_escaped(&out, text);
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ inside a line */

/* The length of a code span at `at` (`+[^`]*?`+), 0 when none starts there. With a closing
   run the span ends after it; without one, a run of two or more backticks still matches
   itself (the first `+ gives one back to the last), a single backtick does not. */
static size_t code_span_length(Str text, size_t at) {
    size_t run = at;
    while (char_at(text, run, '`')) {
        run += 1;
    }
    if (run == at) {
        return 0;
    }
    size_t close = run;
    while (close < text.length && text.data[close] != '`') {
        close += 1;
    }
    if (close < text.length) {
        while (char_at(text, close, '`')) {
            close += 1;
        }
        return close - at;
    }
    return run - at >= 2 ? run - at : 0;
}

/* The length of a tag at `at` (<[^>]+>), 0 when none starts there. */
static size_t tag_length(Str text, size_t at) {
    if (!char_at(text, at, '<')) {
        return 0;
    }
    size_t end = at + 1;
    while (end < text.length && text.data[end] != '>') {
        end += 1;
    }
    return end < text.length && end > at + 1 ? end + 1 - at : 0;
}

/* A link "[label](target)" or "[label](target "title")" at `at`; returns its end, 0 when
   none starts there. Every part stops at the first character it cannot take, and none of the
   later parts could start inside an earlier one, so the scan never needs to go back. */
static size_t link_end(Str text, size_t at, Str *label, Str *target) {
    if (!char_at(text, at, '[')) {
        return 0;
    }
    size_t close = at + 1;
    while (close < text.length && text.data[close] != ']') {
        close += 1;
    }
    if (close == text.length || close == at + 1 || !char_at(text, close + 1, '(')) {
        return 0;
    }
    size_t start = close + 2;
    size_t end = start;
    while (end < text.length && text.data[end] != ')' && !is_space_at(text, end)) {
        end += 1;
    }
    if (end == start || end == text.length) {
        return 0;
    }
    *label = str_slice(text, at + 1, close);
    *target = str_slice(text, start, end);
    if (text.data[end] == ')') {
        return end + 1;
    }
    size_t quote = skip_spaces(text, end);
    if (!char_at(text, quote, '"')) {
        return 0;
    }
    size_t closing = quote + 1;
    while (closing < text.length && text.data[closing] != '"') {
        closing += 1;
    }
    return char_at(text, closing + 1, ')') ? closing + 2 : 0;
}

static Str replace_links(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        Str label;
        Str target;
        size_t end = link_end(text, at, &label, &target);
        if (end == 0) {
            str_builder_append_char(&out, text.data[at]);
            at += 1;
            continue;
        }
        str_builder_append_format(&out, "<a href=\"%.*s\">%.*s</a>", STR_PRINT(target),
                                  STR_PRINT(label));
        at = end;
    }
    return str_builder_result(&out);
}

/* "**text**" (\*\*(.+?)\*\*): the nearest closing pair on the same line. */
static Str replace_bold(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        size_t close = 0;
        if (char_at(text, at, '*') && char_at(text, at + 1, '*')) {
            for (size_t k = at + 2; k + 1 < text.length && text.data[k] != '\n'; k++) {
                if (k >= at + 3 && text.data[k] == '*' && text.data[k + 1] == '*') {
                    close = k;
                    break;
                }
            }
        }
        if (close == 0) {
            str_builder_append_char(&out, text.data[at]);
            at += 1;
            continue;
        }
        str_builder_append_format(&out, "<b>%.*s</b>",
                                  STR_PRINT(str_slice(text, at + 2, close)));
        at = close + 2;
    }
    return str_builder_result(&out);
}

/* "*text*" ((?<![\w*])\*([^*\s][^*]*?)\*(?!\w)): not right after a word or another '*', a
   first character that is neither '*' nor space, and the next '*' not followed by a word
   character; the lazy part cannot pass a '*', so only that next one is a candidate. */
static Str replace_italics(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        size_t close = 0;
        bool may_open = char_at(text, at, '*') && (at == 0 || text.data[at - 1] != '*')
                        && !is_word_before(text, at) && at + 1 < text.length
                        && text.data[at + 1] != '*' && !is_space_at(text, at + 1);
        if (may_open) {
            size_t k = at + 2;
            while (k < text.length && text.data[k] != '*') {
                k += 1;
            }
            close = k < text.length && !is_word_at(text, k + 1) ? k : 0;
        }
        if (close == 0) {
            str_builder_append_char(&out, text.data[at]);
            at += 1;
            continue;
        }
        str_builder_append_format(&out, "<i>%.*s</i>", STR_PRINT(str_slice(text, at + 1, close)));
        at = close + 1;
    }
    return str_builder_result(&out);
}

/* "\*" -> "*" for the characters Markdown lets a backslash escape. */
static Str remove_escapes(Arena *arena, Str text) {
    static const char ESCAPABLE[] = "\\`*_{}[]()#+-.!<>|";
    StrBuilder out;
    str_builder_init(&out, arena);
    for (size_t at = 0; at < text.length; at++) {
        if (text.data[at] == '\\' && at + 1 < text.length && text.data[at + 1] != '\0'
            && strchr(ESCAPABLE, text.data[at + 1]) != nullptr) {
            at += 1;
        }
        str_builder_append_char(&out, text.data[at]);
    }
    return str_builder_result(&out);
}

/* One piece of the split line. As in Python, the test is on the piece's first character,
   not on how it was split: a text piece that starts with an unclosed backtick is code too, and
   one that starts with a '<' that opens no tag passes unchanged. */
static void append_piece(Arena *arena, StrBuilder *out, Str piece) {
    if (piece.length == 0) {
        return;
    }
    if (piece.data[0] == '`') {
        while (piece.length > 0 && piece.data[0] == '`') {
            piece = str_slice(piece, 1, piece.length);
        }
        while (piece.length > 0 && piece.data[piece.length - 1] == '`') {
            piece.length -= 1;
        }
        str_builder_append(out, STR_LIT("<code>"));
        append_escaped(out, piece);
        str_builder_append(out, STR_LIT("</code>"));
        return;
    }
    if (piece.data[0] == '<') {
        str_builder_append(out, piece);
        return;
    }
    piece = replace_links(arena, piece);
    piece = replace_bold(arena, piece);
    piece = replace_italics(arena, piece);
    str_builder_append(out, remove_escapes(arena, piece));
}

/* Code spans and tags split the line (re.split keeps them); the rest is plain Markdown. */
Str docs_win32_markdown_inline(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t plain = 0;
    size_t at = 0;
    while (at < text.length) {
        size_t length = code_span_length(text, at);
        if (length == 0) {
            length = tag_length(text, at);
        }
        if (length == 0) {
            at += 1;
            continue;
        }
        append_piece(arena, &out, str_slice(text, plain, at));
        append_piece(arena, &out, str_slice(text, at, at + length));
        at += length;
        plain = at;
    }
    append_piece(arena, &out, str_slice(text, plain, text.length));
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ line shapes */

/* A code fence (^\s*```\s*([\w+#-]*)) and its language, in lower case. */
static bool read_fence(Arena *arena, Str line, Str *language) {
    size_t at = skip_spaces(line, 0);
    if (!str_starts_with(str_slice(line, at, line.length), STR_LIT("```"))) {
        return false;
    }
    size_t start = skip_spaces(line, at + 3);
    size_t end = start;
    while (end < line.length && (is_word_at(line, end) || line.data[end] == '+'
                                 || line.data[end] == '#' || line.data[end] == '-')) {
        docs_read_utf8(line, &end);
    }
    *language = str_lower(arena, str_slice(line, start, end));
    return true;
}

/* A heading (^(#{1,6})\s+(.*)$ on the trimmed line): its level and text, 0 when none. */
static int read_heading(Str line, Str *text) {
    size_t level = 0;
    while (char_at(line, level, '#')) {
        level += 1;
    }
    if (level == 0 || level > 6 || !is_space_at(line, level)) {
        return 0;
    }
    *text = docs_text_strip(str_slice(line, skip_spaces(line, level), line.length));
    return (int)level;
}

/* A list item (^(\s*)([-*+]|\d+\.)\s+(.*)$): its text and whether it is numbered. */
static bool read_list_item(Str line, Str *text, bool *is_ordered) {
    size_t at = skip_spaces(line, 0);
    size_t after = at;
    if (char_at(line, at, '-') || char_at(line, at, '*') || char_at(line, at, '+')) {
        after = at + 1;
    } else {
        while (after < line.length && line.data[after] >= '0' && line.data[after] <= '9') {
            after += 1;
        }
        if (after == at || !char_at(line, after, '.')) {
            return false;
        }
        after += 1;
    }
    if (!is_space_at(line, after)) {
        return false;
    }
    *text = str_slice(line, skip_spaces(line, after), line.length);
    *is_ordered = line.data[at] >= '0' && line.data[at] <= '9';
    return true;
}

/* A line that starts with a block tag (^\s*</?(table|...|h\d)\b, any case). Each name must
   be followed by a word boundary, so it has to be the whole word after the '<'. */
static bool starts_with_block_tag(Str line) {
    static const char *const NAMES[] = {
        "table", "thead", "tbody", "tr", "td", "th", "dl", "dt", "dd", "ul", "ol", "li", "div",
        "p", "br", "hr", "blockquote", "pre",
    };
    size_t at = skip_spaces(line, 0);
    if (!char_at(line, at, '<')) {
        return false;
    }
    at += char_at(line, at + 1, '/') ? 2 : 1;
    Str word = str_slice(line, at, word_end(line, at));
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        Str name = str_from_cstr(NAMES[i]);
        bool same = word.length == name.length;
        for (size_t k = 0; same && k < name.length; k++) {
            same = (word.data[k] | 0x20) == name.data[k];
        }
        if (same) {
            return true;
        }
    }
    return word.length == 2 && (word.data[0] | 0x20) == 'h' && word.data[1] >= '0'
           && word.data[1] <= '9';
}

/* The anchor of a heading: tags and backslashes dropped, lower case, every run of non-word
   characters made one '-', no '-' at the ends. */
static Str heading_anchor(Arena *arena, Str text) {
    StrBuilder plain;
    str_builder_init(&plain, arena);
    for (size_t at = 0; at < text.length;) {
        size_t tag = tag_length(text, at);
        if (tag > 0 || text.data[at] == '\\') {
            at += tag > 0 ? tag : 1;
            continue;
        }
        str_builder_append_char(&plain, text.data[at]);
        at += 1;
    }
    Str lower = str_lower(arena, str_builder_result(&plain));
    StrBuilder anchor;
    str_builder_init(&anchor, arena);
    for (size_t at = 0; at < lower.length;) {
        if (is_word_at(lower, at)) {
            size_t end = at;
            docs_read_utf8(lower, &end);
            str_builder_append(&anchor, str_slice(lower, at, end));
            at = end;
            continue;
        }
        while (at < lower.length && !is_word_at(lower, at)) {
            at += 1;
        }
        str_builder_append_char(&anchor, '-');
    }
    Str result = str_builder_result(&anchor);
    while (result.length > 0 && result.data[0] == '-') {
        result = str_slice(result, 1, result.length);
    }
    while (result.length > 0 && result.data[result.length - 1] == '-') {
        result.length -= 1;
    }
    return result;
}

/* "---", ":--", "--:": the line under a table's header (^:?-{2,}:?$). */
static bool is_rule_cell(Str cell) {
    size_t at = char_at(cell, 0, ':') ? 1 : 0;
    size_t dashes = at;
    while (char_at(cell, dashes, '-')) {
        dashes += 1;
    }
    size_t end = char_at(cell, dashes, ':') ? dashes + 1 : dashes;
    return dashes - at >= 2 && end == cell.length;
}

/* Every non-empty cell is a rule (a row of empty cells counts, as Python's all()). */
static bool is_rule_row(const Vec *cells) {
    for (size_t i = 0; i < cells->count; i++) {
        Str cell = *(Str *)vec_at(cells, i);
        if (cell.length > 0 && !is_rule_cell(cell)) {
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------ blocks */

typedef struct {
    Arena *arena;
    const Vec *lines;           /* Str */
    size_t at;                  /* the next line */
    Vec out;                    /* Str: pieces of HTML, joined with "\n" */
    Vec paragraph;              /* Str: lines of the paragraph being collected */
} Converter;

static Str line_at(const Converter *converter, size_t index) {
    return *(Str *)vec_at(converter->lines, index);
}

static void emit(Converter *converter, Str html) {
    *(Str *)vec_push(&converter->out) = html;
}

static void flush_paragraph(Converter *converter) {
    if (converter->paragraph.count == 0) {
        return;
    }
    StrBuilder text;
    str_builder_init(&text, converter->arena);
    for (size_t i = 0; i < converter->paragraph.count; i++) {
        if (i > 0) {
            str_builder_append_char(&text, ' ');
        }
        str_builder_append(&text, docs_text_strip(*(Str *)vec_at(&converter->paragraph, i)));
    }
    Str inline_html = docs_win32_markdown_inline(converter->arena, str_builder_result(&text));
    emit(converter, str_format(converter->arena, "<p>%.*s</p>", STR_PRINT(inline_html)));
    converter->paragraph.count = 0;
}

/* The lines from `first` on, joined with "\n". */
static Str joined_lines(Arena *arena, const Vec *lines, size_t first) {
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t i = first; i < lines->count; i++) {
        if (i > first) {
            str_builder_append_char(&text, '\n');
        }
        str_builder_append(&text, *(Str *)vec_at(lines, i));
    }
    return str_builder_result(&text);
}

static void convert_fence(Converter *converter, Str language) {
    Vec body;
    vec_init(&body, converter->arena, sizeof(Str));
    converter->at += 1;
    while (converter->at < converter->lines->count) {
        Str line = line_at(converter, converter->at);
        if (str_starts_with(docs_text_strip(line), STR_LIT("```"))) {
            break;
        }
        *(Str *)vec_push(&body) = line;
        converter->at += 1;
    }
    converter->at += 1;
    bool is_c = str_equal(language, STR_LIT("c")) || str_equal(language, STR_LIT("cpp"))
                || str_equal(language, STR_LIT("c++")) || str_equal(language, STR_LIT("h"));
    StrBuilder html;
    str_builder_init(&html, converter->arena);
    str_builder_append_format(&html, "<div class=\"%s\"><pre>", is_c ? "source-c" : "source-text");
    append_escaped(&html, joined_lines(converter->arena, &body, 0));
    str_builder_append(&html, STR_LIT("</pre></div>"));
    emit(converter, str_builder_result(&html));
}

/* Learn's section headings: "## -parameters" and the like. */
static const char *const SECTIONS[][2] = {
    { "-description", "" },           { "-parameters", "Parameters" },
    { "-returns", "Return value" },   { "-remarks", "Remarks" },
    { "-see-also", "See also" },      { "-struct-fields", "Members" },
    { "-syntax", "Syntax" },
};

/* "-param NAME rest" or "-field NAME rest" (^-(param|field)\s+(\S+)\s*(.*)$). */
static bool read_member_heading(Str text, Str *what, Str *name, Str *rest) {
    static const char *const WHATS[] = { "param", "field" };
    for (size_t i = 0; i < 2; i++) {
        Str word = str_from_cstr(WHATS[i]);
        if (!char_at(text, 0, '-') || !str_starts_with(str_slice(text, 1, text.length), word)) {
            continue;
        }
        size_t at = 1 + word.length;
        if (!is_space_at(text, at)) {
            continue;
        }
        size_t start = skip_spaces(text, at);
        size_t end = start;
        while (end < text.length && !is_space_at(text, end)) {
            end += 1;
        }
        if (end == start) {
            continue;
        }
        *what = word;
        *name = str_slice(text, start, end);
        *rest = str_slice(text, skip_spaces(text, end), text.length);
        return true;
    }
    return false;
}

static void convert_heading(Converter *converter, int level, Str text) {
    Arena *arena = converter->arena;
    converter->at += 1;
    if (level == 1) {
        return;
    }
    Str what;
    Str name;
    Str rest;
    if (read_member_heading(text, &what, &name, &rest)) {
        StrBuilder html;
        str_builder_init(&html, arena);
        str_builder_append_format(&html, "<h4 id=\"%.*s-%.*s\"><code>", STR_PRINT(what),
                                  STR_PRINT(name));
        append_escaped(&html, name);
        str_builder_append(&html, STR_LIT("</code> "));
        append_escaped(&html, rest);
        str_builder_append(&html, STR_LIT("</h4>"));
        emit(converter, str_builder_result(&html));
        return;
    }
    for (size_t i = 0; i < sizeof SECTIONS / sizeof SECTIONS[0]; i++) {
        if (str_equal(text, str_from_cstr(SECTIONS[i][0]))) {
            if (SECTIONS[i][1][0] != '\0') {
                emit(converter, str_format(arena, "<h3 id=\"%s\">%s</h3>", SECTIONS[i][0] + 1,
                                           SECTIONS[i][1]));
            }
            return;
        }
    }
    int html_level = level + 1 < 4 ? level + 1 : 4;
    Str anchor = heading_anchor(arena, text);
    Str inline_html = docs_win32_markdown_inline(arena, text);
    emit(converter, str_format(arena, "<h%d id=\"%.*s\">%.*s</h%d>", html_level, STR_PRINT(anchor),
                               STR_PRINT(inline_html), html_level));
}

static void convert_table(Converter *converter) {
    Arena *arena = converter->arena;
    Vec rows;                   /* Vec of Str per row */
    vec_init(&rows, arena, sizeof(Vec));
    while (converter->at < converter->lines->count) {
        Str line = docs_text_strip(line_at(converter, converter->at));
        if (!char_at(line, 0, '|')) {
            break;
        }
        *(Vec *)vec_push(&rows) = docs_markdown_split_row(arena, line);
        converter->at += 1;
    }
    bool has_header = rows.count > 1 && is_rule_row(vec_at(&rows, 1));
    StrBuilder html;
    str_builder_init(&html, arena);
    str_builder_append(&html, STR_LIT("<table>"));
    for (size_t r = 0; r < rows.count; r++) {
        const Vec *cells = vec_at(&rows, r);
        if (r == 1 && is_rule_row(cells)) {
            continue;
        }
        const char *tag = r == 0 && has_header ? "th" : "td";
        str_builder_append(&html, STR_LIT("<tr>"));
        for (size_t c = 0; c < cells->count; c++) {
            Str cell = docs_win32_markdown_inline(arena, *(Str *)vec_at(cells, c));
            str_builder_append_format(&html, "<%s>%.*s</%s>", tag, STR_PRINT(cell), tag);
        }
        str_builder_append(&html, STR_LIT("</tr>"));
    }
    str_builder_append(&html, STR_LIT("</table>"));
    emit(converter, str_builder_result(&html));
}

/* "[!NOTE]" alone on the first line of a quote: the alert's kind. */
static bool read_alert(Str line, Str *kind) {
    if (!str_starts_with(line, STR_LIT("[!"))) {
        return false;
    }
    size_t end = word_end(line, 2);
    if (end == 2 || !char_at(line, end, ']') || end + 1 != line.length) {
        return false;
    }
    *kind = str_slice(line, 2, end);
    return true;
}

static void convert_quote(Converter *converter) {
    Arena *arena = converter->arena;
    Vec quote;
    vec_init(&quote, arena, sizeof(Str));
    while (converter->at < converter->lines->count) {
        Str line = line_at(converter, converter->at);
        if (!char_at(docs_text_strip(line), 0, '>')) {
            break;
        }
        size_t at = skip_spaces(line, 0) + 1;
        at += docs_text_space_length(line, at);
        *(Str *)vec_push(&quote) = str_slice(line, at, line.length);
        converter->at += 1;
    }
    Str kind;
    size_t first = 0;
    StrBuilder html;
    str_builder_init(&html, arena);
    str_builder_append(&html, STR_LIT("<dl><dd>"));
    if (read_alert(docs_text_strip(*(Str *)vec_at(&quote, 0)), &kind)) {
        /* str.capitalize(): the first letter upper case, the rest lower */
        Str head = str_upper(arena, str_slice(kind, 0, 1));
        Str tail = str_lower(arena, str_slice(kind, 1, kind.length));
        str_builder_append_format(&html, "<p><b>%.*s%.*s</b></p>", STR_PRINT(head),
                                  STR_PRINT(tail));
        first = 1;
    }
    Str inner = joined_lines(arena, &quote, first);
    str_builder_append(&html, docs_win32_markdown_html(arena, inner));
    str_builder_append(&html, STR_LIT("</dd></dl>"));
    emit(converter, str_builder_result(&html));
}

static void convert_list(Converter *converter, bool is_ordered) {
    Arena *arena = converter->arena;
    Vec items;                  /* Vec of Str per item */
    vec_init(&items, arena, sizeof(Vec));
    while (converter->at < converter->lines->count) {
        Str line = line_at(converter, converter->at);
        Str text;
        bool numbered;
        if (read_list_item(line, &text, &numbered)) {
            Vec *item = vec_push(&items);
            vec_init(item, arena, sizeof(Str));
            *(Str *)vec_push(item) = text;
        } else if (!docs_text_is_blank(line) && (char_at(line, 0, ' ') || char_at(line, 0, '\t'))
                   && items.count > 0) {
            *(Str *)vec_push(vec_at(&items, items.count - 1)) = docs_text_strip(line);
        } else {
            break;
        }
        converter->at += 1;
    }
    const char *tag = is_ordered ? "ol" : "ul";
    StrBuilder html;
    str_builder_init(&html, arena);
    str_builder_append_format(&html, "<%s>", tag);
    for (size_t i = 0; i < items.count; i++) {
        const Vec *item = vec_at(&items, i);
        StrBuilder text;
        str_builder_init(&text, arena);
        for (size_t k = 0; k < item->count; k++) {
            if (k > 0) {
                str_builder_append_char(&text, ' ');
            }
            str_builder_append(&text, *(Str *)vec_at(item, k));
        }
        Str inline_html = docs_win32_markdown_inline(arena, str_builder_result(&text));
        str_builder_append_format(&html, "<li>%.*s</li>", STR_PRINT(inline_html));
    }
    str_builder_append_format(&html, "</%s>", tag);
    emit(converter, str_builder_result(&html));
}

static void convert_line(Converter *converter) {
    Arena *arena = converter->arena;
    Str line = line_at(converter, converter->at);
    Str trimmed = docs_text_strip(line);
    Str language;
    Str text;
    bool is_ordered;
    int level;
    if (read_fence(arena, line, &language)) {
        flush_paragraph(converter);
        convert_fence(converter, language);
    } else if ((level = read_heading(trimmed, &text)) > 0) {
        flush_paragraph(converter);
        convert_heading(converter, level, text);
    } else if (char_at(trimmed, 0, '|')) {
        flush_paragraph(converter);
        convert_table(converter);
    } else if (char_at(trimmed, 0, '>')) {
        flush_paragraph(converter);
        convert_quote(converter);
    } else if (read_list_item(line, &text, &is_ordered) && !starts_with_block_tag(line)) {
        flush_paragraph(converter);
        convert_list(converter, is_ordered);
    } else if (trimmed.length == 0) {
        flush_paragraph(converter);
        converter->at += 1;
    } else if (starts_with_block_tag(line)) {
        flush_paragraph(converter);
        emit(converter, docs_win32_markdown_inline(arena, line));
        converter->at += 1;
    } else {
        *(Str *)vec_push(&converter->paragraph) = line;
        converter->at += 1;
    }
}

Str docs_win32_markdown_html(Arena *arena, Str markdown) {
    Str text = docs_text_replace(arena, markdown, STR_LIT("\r\n"), STR_LIT("\n"));
    if (str_starts_with(text, STR_LIT("---"))) {
        size_t end = find_from(text, 3, STR_LIT("\n---"));
        if (end < text.length) {
            text = str_slice(text, end + 4, text.length);
        }
    }
    Vec lines;
    vec_init(&lines, arena, sizeof(Str));
    size_t start = 0;
    for (size_t i = 0; i <= text.length; i++) {
        if (i == text.length || text.data[i] == '\n') {
            *(Str *)vec_push(&lines) = str_slice(text, start, i);
            start = i + 1;
        }
    }
    Converter converter = { .arena = arena, .lines = &lines };
    vec_init(&converter.out, arena, sizeof(Str));
    vec_init(&converter.paragraph, arena, sizeof(Str));
    while (converter.at < lines.count) {
        convert_line(&converter);
    }
    flush_paragraph(&converter);
    return joined_lines(arena, &converter.out, 0);
}
