/*
 * docs/html.c — HTML as Python's HTMLParser reads it. See html.h.
 *
 * The tokenizer is a port of HTMLParser.goahead (Python 3.14) with convert_charrefs=True,
 * reading a whole page at once: text runs up to the next '<'; at a '<' comes a start tag, an
 * end tag, a comment, a declaration or a processing instruction, or else the '<' is text. The
 * regular expressions of html/parser.py (locatetagend, tagfind_tolerant, attrfind_tolerant)
 * became the scanning functions below, each named after what it matched. A construct left
 * open at the end of the page (a comment without "-->") swallows the rest, as it does there.
 */
#include "docs/html.h"

#include <string.h>

#include "docs/unicode61.h"

/* ------------------------------------------------------------------ character references */

static const char ENTITIES[] = {
#embed "entities.txt"
};

/* entities.txt: fixed-width records after the comment lines; see its header. */
constexpr size_t ENTITY_NAME_WIDTH = 32;
constexpr size_t ENTITY_RECORD_SIZE = 47;

static int compare_bytes(Str a, Str b) {
    size_t common = a.length < b.length ? a.length : b.length;
    int order = common > 0 ? memcmp(a.data, b.data, common) : 0;
    if (order != 0) {
        return order;
    }
    return a.length < b.length ? -1 : a.length > b.length ? 1 : 0;
}

static uint32_t parse_hex_field(const char *field) {
    uint32_t value = 0;
    for (size_t i = 0; i < 6; i++) {
        char c = field[i];
        value = value * 16 + (uint32_t)(c <= '9' ? c - '0' : c - 'A' + 10);
    }
    return value;
}

/* The code points of the reference called `name` (with its ';', if any); 0 when unknown. */
static size_t find_entity(Str name, uint32_t codes[2]) {
    Str table = { ENTITIES, sizeof ENTITIES };
    size_t first = 0;
    while (first < table.length && table.data[first] == '#') {
        while (table.data[first] != '\n') {
            first += 1;
        }
        first += 1;
    }
    size_t low = 0;
    size_t high = (table.length - first) / ENTITY_RECORD_SIZE;
    while (low < high) {
        size_t middle = (low + high) / 2;
        const char *record = table.data + first + middle * ENTITY_RECORD_SIZE;
        Str record_name = { record, ENTITY_NAME_WIDTH };
        while (record_name.data[record_name.length - 1] == ' ') {
            record_name.length -= 1;
        }
        int order = compare_bytes(name, record_name);
        if (order == 0) {
            codes[0] = parse_hex_field(record + ENTITY_NAME_WIDTH + 1);
            if (record[ENTITY_NAME_WIDTH + 8] == '-') {
                return 1;
            }
            codes[1] = parse_hex_field(record + ENTITY_NAME_WIDTH + 8);
            return 2;
        }
        if (order < 0) {
            high = middle;
        } else {
            low = middle + 1;
        }
    }
    return 0;
}

/* Numeric references 0x80-0x9F mean windows-1252, as browsers read them
   (html._invalid_charrefs). */
static const uint16_t WINDOWS_1252[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

/* Code points HTML5 forbids in a reference; html.unescape turns them into nothing. */
static bool is_forbidden_code(uint32_t code) {
    return (code >= 0x01 && code <= 0x08) || code == 0x0B || (code >= 0x0E && code <= 0x1F)
           || (code >= 0x7F && code <= 0x9F) || (code >= 0xFDD0 && code <= 0xFDEF)
           || (code & 0xFFFE) == 0xFFFE;
}

static void append_numeric(StrBuilder *out, uint32_t code) {
    if (code == 0) {
        str_builder_append_utf8(out, 0xFFFD);
    } else if (code == 0x0D) {
        str_builder_append_char(out, '\r');
    } else if (code >= 0x80 && code <= 0x9F) {
        str_builder_append_utf8(out, WINDOWS_1252[code - 0x80]);
    } else if ((code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF) {
        str_builder_append_utf8(out, 0xFFFD);
    } else if (!is_forbidden_code(code)) {
        str_builder_append_utf8(out, code);
    }
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_hex_digit(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool is_ascii_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static uint32_t digit_value(char c) {
    return is_digit(c) ? (uint32_t)(c - '0') : (uint32_t)((c | 0x20) - 'a' + 10);
}

/* "&#38" or "&#x26" at `at` (the ';' is optional); false when there is none. The value stops
   growing past the last code point, which keeps it out of the valid range. */
static bool read_numeric(Str text, size_t at, uint32_t *code, size_t *end) {
    size_t p = at + 2;
    uint32_t base = 10;
    if (p < text.length && (text.data[p] == 'x' || text.data[p] == 'X')
        && p + 1 < text.length && is_hex_digit(text.data[p + 1])) {
        base = 16;
        p += 1;
    } else if (p >= text.length || !is_digit(text.data[p])) {
        return false;
    }
    uint32_t value = 0;
    while (p < text.length && (base == 16 ? is_hex_digit(text.data[p]) : is_digit(text.data[p]))) {
        value = value > 0x10FFFF ? value : value * base + digit_value(text.data[p]);
        p += 1;
    }
    *code = value;
    *end = p;
    return true;
}

static void append_codes(StrBuilder *out, const uint32_t *codes, size_t count) {
    for (size_t i = 0; i < count; i++) {
        str_builder_append_utf8(out, codes[i]);
    }
}

/* The reference at `at` (a '&') as html._replace_charref replaces it: true with its
   replacement appended and `end` past it, false when the '&' starts no reference. */
static bool replace_reference(StrBuilder *out, Str text, size_t at, size_t *end) {
    size_t p = at + 1;
    if (p < text.length && text.data[p] == '#') {
        uint32_t code;
        if (!read_numeric(text, at, &code, end)) {
            return false;
        }
        if (*end < text.length && text.data[*end] == ';') {
            *end += 1;
        }
        append_numeric(out, code);
        return true;
    }

    /* A name: up to 32 characters that are not white space, '<', '&', '#' or ';'. */
    size_t q = p;
    size_t characters = 0;
    size_t ascii_prefix = SIZE_MAX;
    while (q < text.length && characters < 32 && strchr("\t\n\f <&#;", text.data[q]) == nullptr) {
        if ((uint8_t)text.data[q] >= 0x80 && ascii_prefix == SIZE_MAX) {
            ascii_prefix = q - p;
        }
        docs_read_utf8(text, &q);
        characters += 1;
    }
    if (characters == 0) {
        return false;
    }
    if (q < text.length && text.data[q] == ';') {
        q += 1;
        characters += 1;
    }
    *end = q;
    Str name = str_slice(text, p, q);
    uint32_t codes[2];
    size_t count = find_entity(name, codes);
    if (count > 0) {
        append_codes(out, codes, count);
        return true;
    }

    /* The longest known name the text starts with ("&notit;" is "¬it;"). Names are ASCII,
       so only the prefixes before the first other character can match. */
    size_t longest = characters - 1 < ascii_prefix ? characters - 1 : ascii_prefix;
    for (size_t x = longest; x >= 2; x--) {
        count = find_entity(str_slice(text, p, p + x), codes);
        if (count > 0) {
            append_codes(out, codes, count);
            str_builder_append(out, str_slice(text, p + x, q));
            return true;
        }
    }
    str_builder_append(out, str_slice(text, at, q));
    return true;
}

Str docs_html_unescape(Arena *arena, Str text) {
    if (memchr(text.data, '&', text.length) == nullptr) {
        return text;
    }
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        size_t end;
        if (text.data[at] == '&' && replace_reference(&out, text, at, &end)) {
            at = end;
            continue;
        }
        str_builder_append_char(&out, text.data[at]);
        at += 1;
    }
    return str_builder_result(&out);
}

/* Attribute values follow a stricter rule (html/parser.py, _replace_attr_charref): a name
   is replaced only when it is known exactly and not followed by '=', so a URL such as
   "?a=1&copy=2" keeps its "&copy". */
static Str unescape_attribute(Arena *arena, Str value) {
    if (memchr(value.data, '&', value.length) == nullptr) {
        return value;
    }
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < value.length) {
        if (value.data[at] != '&') {
            str_builder_append_char(&out, value.data[at]);
            at += 1;
            continue;
        }
        size_t q;
        uint32_t code;
        bool is_numeric = at + 1 < value.length && value.data[at + 1] == '#';
        if (is_numeric) {
            if (!read_numeric(value, at, &code, &q)) {
                str_builder_append_char(&out, '&');
                at += 1;
                continue;
            }
        } else if (at + 1 < value.length && is_ascii_letter(value.data[at + 1])) {
            q = at + 2;
            while (q < value.length
                   && (is_ascii_letter(value.data[q]) || is_digit(value.data[q]))) {
                q += 1;
            }
        } else {
            str_builder_append_char(&out, '&');
            at += 1;
            continue;
        }
        if (q < value.length && (value.data[q] == ';' || value.data[q] == '=')) {
            q += 1;
        }
        Str reference = str_slice(value, at, q);
        uint32_t codes[2];
        bool is_known_name = value.data[q - 1] != '='
                             && find_entity(str_slice(value, at + 1, q), codes) > 0;
        if (is_numeric || is_known_name) {
            str_builder_append(&out, docs_html_unescape(arena, reference));
        } else {
            str_builder_append(&out, reference);
        }
        at = q;
    }
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ tokens */

typedef struct {
    Arena *arena;
    Str html;
    Vec *tokens;
    Str raw_element;            /* inside <script>, <title>...: the element; empty otherwise */
    bool raw_is_escaped;        /* <title> and <textarea>: references are still replaced */
} Reader;

static bool is_tag_space(char c) {
    return c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == ' ';
}

static bool starts_with_at(Str text, size_t at, const char *prefix) {
    size_t length = strlen(prefix);
    return at + length <= text.length && memcmp(text.data + at, prefix, length) == 0;
}

static void add_text(Reader *reader, Str text) {
    DocsHtmlToken *token = vec_push(reader->tokens);
    token->kind = DOCS_HTML_TEXT;
    token->text = text;
}

static size_t skip_chars(Str text, size_t at, const char *set) {
    while (at < text.length && strchr(set, text.data[at]) != nullptr) {
        at += 1;
    }
    return at;
}

static size_t skip_other_chars(Str text, size_t at, const char *set) {
    while (at < text.length && strchr(set, text.data[at]) == nullptr) {
        at += 1;
    }
    return at;
}

/* After an attribute name: "= value" with a quoted or bare value. Returns where it ends and
   the value as written (quotes included), or SIZE_MAX when there is none. A quote that is
   never closed is not a value. */
static size_t attribute_value(Str html, size_t at, Str *written) {
    size_t p = skip_chars(html, at, "\t\n\r\f ");
    if (p >= html.length || html.data[p] != '=') {
        return SIZE_MAX;
    }
    p = skip_chars(html, p + 1, "\t\n\r\f ");
    size_t end;
    if (p < html.length && (html.data[p] == '\'' || html.data[p] == '"')) {
        const char *close = memchr(html.data + p + 1, html.data[p], html.length - p - 1);
        if (close == nullptr) {
            return SIZE_MAX;
        }
        end = (size_t)(close - html.data) + 1;
    } else {
        end = skip_other_chars(html, p, ">\t\n\r\f ");
    }
    *written = str_slice(html, p, end);
    return end;
}

/* Whether an attribute name may start at `at`: the character before it is white space, '/'
   or a quote, and the one at `at` starts a name. */
static bool attribute_starts(Str html, size_t at) {
    return at < html.length && strchr("'\"\t\n\r\f /", html.data[at - 1]) != nullptr
           && strchr("\t\n\r\f />", html.data[at]) == nullptr;
}

/* Where the tag whose name starts at `at` ends (locatetagend): after its '>', or wherever the
   scan stopped when it has none. */
static size_t tag_end(Str html, size_t at) {
    size_t p = skip_other_chars(html, at + 1, "\t\n\r\f />");
    p = skip_chars(html, p, "\t\n\r\f /");
    while (attribute_starts(html, p)) {
        size_t q = skip_other_chars(html, p + 1, "\t\n\r\f /=>");
        Str written;
        size_t value_end = attribute_value(html, q, &written);
        if (value_end != SIZE_MAX) {
            q = value_end;
        }
        p = skip_chars(html, q, "\t\n\r\f /");
    }
    return p < html.length && html.data[p] == '>' ? p + 1 : p;
}

/* White space, and '/' not followed by '>', after a tag name or an attribute. */
static size_t skip_tag_spaces(Str html, size_t at) {
    while (at < html.length && (is_tag_space(html.data[at])
                                || (html.data[at] == '/'
                                    && !(at + 1 < html.length && html.data[at + 1] == '>')))) {
        at += 1;
    }
    return at;
}

static bool is_name_in(Str name, const char *const *names) {
    for (size_t i = 0; names[i] != nullptr; i++) {
        if (str_equal(name, str_from_cstr(names[i]))) {
            return true;
        }
    }
    return false;
}

/* Elements whose contents are text up to their end tag (HTMLParser's CDATA_CONTENT_ELEMENTS
   and RCDATA_CONTENT_ELEMENTS). */
static const char *const RAW_ELEMENTS[] = {
    "script", "style", "xmp", "iframe", "noembed", "noframes", "plaintext", nullptr,
};
static const char *const ESCAPED_RAW_ELEMENTS[] = { "textarea", "title", nullptr };

/* A start tag at `at` (a '<' and a letter); returns where it ends, or SIZE_MAX without '>'. */
static size_t read_start_tag(Reader *reader, size_t at) {
    Str html = reader->html;
    size_t end = tag_end(html, at + 1);
    if (html.data[end - 1] != '>') {
        return SIZE_MAX;
    }
    size_t name_end = skip_other_chars(html, at + 2, "\t\n\r\f />");
    Str name = str_lower(reader->arena, str_slice(html, at + 1, name_end));
    Vec attributes;
    vec_init(&attributes, reader->arena, sizeof(DocsHtmlAttribute));
    size_t k = skip_tag_spaces(html, name_end);
    while (k < end && attribute_starts(html, k)) {
        size_t name_stop = skip_other_chars(html, k + 1, "\t\n\r\f /=>");
        DocsHtmlAttribute *attribute = vec_push(&attributes);
        attribute->name = str_lower(reader->arena, str_slice(html, k, name_stop));
        Str written = STR_LIT("");
        size_t value_end = attribute_value(html, name_stop, &written);
        size_t next = name_stop;
        if (value_end != SIZE_MAX) {
            next = value_end;
            if (written.length >= 2 && (written.data[0] == '\'' || written.data[0] == '"')
                && written.data[written.length - 1] == written.data[0]) {
                written = str_slice(written, 1, written.length - 1);
            }
            attribute->value = unescape_attribute(reader->arena, written);
        }
        k = skip_tag_spaces(html, next);
    }

    Str rest = str_trim(str_slice(html, k, end));
    if (!str_equal(rest, STR_LIT(">")) && !str_equal(rest, STR_LIT("/>"))) {
        add_text(reader, str_slice(html, at, end));     /* not a tag after all */
        return end;
    }
    DocsHtmlToken *token = vec_push(reader->tokens);
    token->kind = rest.length == 2 ? DOCS_HTML_EMPTY : DOCS_HTML_START;
    token->text = name;
    token->attributes = attributes;
    if (token->kind == DOCS_HTML_START && is_name_in(name, RAW_ELEMENTS)) {
        reader->raw_element = name;
        reader->raw_is_escaped = false;
    } else if (token->kind == DOCS_HTML_START && is_name_in(name, ESCAPED_RAW_ELEMENTS)) {
        reader->raw_element = name;
        reader->raw_is_escaped = true;
    }
    return end;
}

/* "</name ...>" at `at`; returns where it ends, or SIZE_MAX when it never closes. */
static size_t read_end_tag(Reader *reader, size_t at) {
    Str html = reader->html;
    if (memchr(html.data + at + 2, '>', html.length - at - 2) == nullptr) {
        return SIZE_MAX;
    }
    if (!is_ascii_letter(html.data[at + 2])) {
        if (html.data[at + 2] == '>') {
            return at + 3;                              /* "</>" is ignored */
        }
        const char *close = memchr(html.data + at + 2, '>', html.length - at - 2);
        return (size_t)(close - html.data) + 1;         /* a bogus comment */
    }
    size_t end = tag_end(html, at + 2);
    if (html.data[end - 1] != '>') {
        return SIZE_MAX;
    }
    size_t name_end = skip_other_chars(html, at + 3, "\t\n\r\f />");
    DocsHtmlToken *token = vec_push(reader->tokens);
    token->kind = DOCS_HTML_END;
    token->text = str_lower(reader->arena, str_slice(html, at + 2, name_end));
    reader->raw_element = STR_LIT("");
    return end;
}

static size_t find_from(Str text, size_t at, const char *needle) {
    size_t found;
    return str_find(str_slice(text, at, text.length), str_from_cstr(needle), &found) ? at + found
                                                                                  : SIZE_MAX;
}

/* "<!--" at `at`: an empty comment closes at the first ">" or "->", any other at "-->" or
   "--!>". */
static size_t read_comment(Str html, size_t at) {
    size_t p = at + 4;
    if (starts_with_at(html, p, ">")) {
        return p + 1;
    }
    if (starts_with_at(html, p, "->")) {
        return p + 2;
    }
    for (; p + 2 < html.length; p++) {
        if (starts_with_at(html, p, "-->")) {
            return p + 3;
        }
        if (starts_with_at(html, p, "--!>")) {
            return p + 4;
        }
    }
    return SIZE_MAX;
}

static size_t past(size_t found, size_t length) {
    return found == SIZE_MAX ? SIZE_MAX : found + length;
}

/* "<!" that is not a comment: CDATA, a doctype, or a bogus comment up to '>'. */
static size_t read_declaration(Str html, size_t at) {
    if (starts_with_at(html, at, "<![CDATA[")) {
        return past(find_from(html, at + 9, "]]>"), 3);
    }
    if (at + 9 <= html.length) {
        Str start = str_slice(html, at, at + 9);
        char lowered[9];
        for (size_t i = 0; i < 9; i++) {
            char c = start.data[i];
            lowered[i] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
        }
        if (memcmp(lowered, "<!doctype", 9) == 0) {
            return past(find_from(html, at + 9, ">"), 1);
        }
    }
    return past(find_from(html, at + 2, ">"), 1);
}

/* Inside a raw element: where "</name" followed by a tag separator starts, any case. */
static size_t find_raw_end(const Reader *reader, size_t at) {
    Str html = reader->html;
    Str name = reader->raw_element;
    if (str_equal(name, STR_LIT("plaintext"))) {
        return SIZE_MAX;
    }
    for (size_t p = at; p + 2 + name.length < html.length; p++) {
        if (html.data[p] != '<' || html.data[p + 1] != '/') {
            continue;
        }
        bool same = true;
        for (size_t i = 0; i < name.length && same; i++) {
            char c = html.data[p + 2 + i];
            same = (c >= 'A' && c <= 'Z' ? (char)(c + 32) : c) == name.data[i];
        }
        if (same && strchr("\t\n\r\f />", html.data[p + 2 + name.length]) != nullptr) {
            return p;
        }
    }
    return SIZE_MAX;
}

static void add_run(Reader *reader, size_t begin, size_t end) {
    Str text = str_slice(reader->html, begin, end);
    bool escaped = reader->raw_element.length == 0 || reader->raw_is_escaped;
    add_text(reader, escaped ? docs_html_unescape(reader->arena, text) : text);
}

Vec docs_html_tokens(Arena *arena, Str html) {
    Vec tokens;
    vec_init(&tokens, arena, sizeof(DocsHtmlToken));
    Reader reader = { .arena = arena, .html = html, .tokens = &tokens, .raw_element = STR_LIT("") };
    size_t at = 0;
    size_t n = html.length;
    while (at < n) {
        size_t next;
        if (reader.raw_element.length == 0) {
            const char *open = memchr(html.data + at, '<', n - at);
            next = open != nullptr ? (size_t)(open - html.data) : n;
        } else {
            next = find_raw_end(&reader, at);
            if (next == SIZE_MAX) {
                break;
            }
        }
        if (at < next) {
            add_run(&reader, at, next);
        }
        at = next;
        if (at == n) {
            break;
        }

        size_t end;
        if (at + 1 < n && is_ascii_letter(html.data[at + 1])) {
            end = read_start_tag(&reader, at);
        } else if (starts_with_at(html, at, "</")) {
            end = read_end_tag(&reader, at);
        } else if (starts_with_at(html, at, "<!--")) {
            end = read_comment(html, at);
        } else if (starts_with_at(html, at, "<?")) {
            end = past(find_from(html, at + 2, ">"), 1);
        } else if (starts_with_at(html, at, "<!")) {
            end = read_declaration(html, at);
        } else {
            add_text(&reader, STR_LIT("<"));
            end = at + 1;
        }
        if (end == SIZE_MAX) {
            /* Unfinished at the end of the page: only a lone "</" survives, as text. */
            if (at + 2 == n && starts_with_at(html, at, "</")) {
                add_text(&reader, STR_LIT("</"));
            }
            end = n;
        }
        at = end;
    }
    if (at < n) {
        add_run(&reader, at, n);
    }
    return tokens;
}

Str docs_html_attribute(const Vec *attributes, Str name) {
    Str value = STR_LIT("");
    for (size_t i = 0; i < attributes->count; i++) {
        const DocsHtmlAttribute *attribute = vec_at(attributes, i);
        if (str_equal(attribute->name, name)) {
            value = attribute->value;
        }
    }
    return value;
}

/* ------------------------------------------------------------------ tree */

static const char *const VOID_ELEMENTS[] = {
    "br", "img", "hr", "meta", "link", "input", "wbr", "col", "area", "base", "source", nullptr,
};

static DocsHtmlNode *add_node(Arena *arena, DocsHtmlNode *parent) {
    DocsHtmlNode *node = arena_alloc(arena, sizeof(DocsHtmlNode));
    vec_init(&node->attributes, arena, sizeof(DocsHtmlAttribute));
    vec_init(&node->children, arena, sizeof(DocsHtmlNode *));
    node->parent = parent;
    if (parent != nullptr) {
        *(DocsHtmlNode **)vec_push(&parent->children) = node;
    }
    return node;
}

DocsHtmlNode *docs_html_tree(Arena *arena, Str html) {
    DocsHtmlNode *root = add_node(arena, nullptr);
    root->tag = STR_LIT("root");
    DocsHtmlNode *current = root;
    Vec tokens = docs_html_tokens(arena, html);
    for (size_t i = 0; i < tokens.count; i++) {
        const DocsHtmlToken *token = vec_at(&tokens, i);
        if (token->kind == DOCS_HTML_TEXT) {
            DocsHtmlNode *text = add_node(arena, current);
            text->is_text = true;
            text->text = token->text;
        } else if (token->kind == DOCS_HTML_END) {
            DocsHtmlNode *open = current;
            while (open != nullptr && !str_equal(open->tag, token->text)) {
                open = open->parent;
            }
            if (open != nullptr && open->parent != nullptr) {
                current = open->parent;
            }
        } else {
            DocsHtmlNode *element = add_node(arena, current);
            element->tag = token->text;
            element->attributes = token->attributes;
            if (token->kind == DOCS_HTML_START && !is_name_in(token->text, VOID_ELEMENTS)) {
                current = element;
            }
        }
    }
    return root;
}

Str docs_html_node_attribute(const DocsHtmlNode *node, Str name) {
    return docs_html_attribute(&node->attributes, name);
}

bool docs_html_node_has_class(const DocsHtmlNode *node, Str name) {
    Str classes = docs_html_node_attribute(node, STR_LIT("class"));
    size_t at = 0;
    while (at < classes.length) {
        while (at < classes.length && str_is_space(classes.data[at])) {
            at += 1;
        }
        size_t begin = at;
        while (at < classes.length && !str_is_space(classes.data[at])) {
            at += 1;
        }
        if (at > begin && str_equal(str_slice(classes, begin, at), name)) {
            return true;
        }
    }
    return false;
}

DocsHtmlNode *docs_html_node_child(const DocsHtmlNode *node, size_t index) {
    return *(DocsHtmlNode **)vec_at(&node->children, index);
}

bool docs_html_node_is(const DocsHtmlNode *node, Str tag) {
    return !node->is_text && str_equal(node->tag, tag);
}

bool docs_html_node_has_id(const DocsHtmlNode *node, Str id) {
    return str_equal(docs_html_node_attribute(node, STR_LIT("id")), id);
}

static void append_node_text(StrBuilder *out, const DocsHtmlNode *node) {
    if (node->is_text) {
        str_builder_append(out, node->text);
        return;
    }
    if (str_equal(node->tag, STR_LIT("br"))) {
        str_builder_append_char(out, '\n');
        return;
    }
    for (size_t i = 0; i < node->children.count; i++) {
        append_node_text(out, docs_html_node_child(node, i));
    }
}

Str docs_html_node_text(Arena *arena, const DocsHtmlNode *node) {
    StrBuilder out;
    str_builder_init(&out, arena);
    append_node_text(&out, node);
    return str_builder_result(&out);
}

DocsHtmlNode *docs_html_find_first(const DocsHtmlNode *node, DocsHtmlTest test, Str what) {
    for (size_t i = 0; i < node->children.count; i++) {
        DocsHtmlNode *child = docs_html_node_child(node, i);
        if (child->is_text) {
            continue;
        }
        if (test(child, what)) {
            return child;
        }
        DocsHtmlNode *below = docs_html_find_first(child, test, what);
        if (below != nullptr) {
            return below;
        }
    }
    return nullptr;
}

void docs_html_find_all(const DocsHtmlNode *node, DocsHtmlTest test, Str what, Vec *found) {
    for (size_t i = 0; i < node->children.count; i++) {
        DocsHtmlNode *child = docs_html_node_child(node, i);
        if (child->is_text) {
            continue;
        }
        if (test(child, what)) {
            *(DocsHtmlNode **)vec_push(found) = child;
        }
        docs_html_find_all(child, test, what, found);
    }
}
