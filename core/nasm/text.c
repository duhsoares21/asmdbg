/*
 * nasm/text.c — comments, strings, lines and names in NASM source. See text.h.
 */
#include "nasm/text.h"

#include <string.h>

Str nasm_strip_comment(Str line) {
    char quote = '\0';
    for (size_t i = 0; i < line.length; i++) {
        char c = line.data[i];
        if (quote != '\0') {
            if (c == quote) {
                quote = '\0';
            }
        } else if (c == '\'' || c == '"' || c == '`') {
            quote = c;
        } else if (c == ';') {
            return str_slice(line, 0, i);
        }
    }
    return line;
}

bool nasm_is_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
           || (unsigned char)c >= 0x80 || (c != '\0' && strchr("_.?$@#~", c) != nullptr);
}

bool nasm_is_name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || c == '@';
}

bool nasm_is_space(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r') || (c >= 0x1C && c <= 0x1F);
}

Str nasm_trim_end(Str text) {
    while (text.length > 0 && nasm_is_space(text.data[text.length - 1])) {
        text.length -= 1;
    }
    return text;
}

Str nasm_trim(Str text) {
    text = nasm_trim_end(text);
    size_t start = 0;
    while (start < text.length && nasm_is_space(text.data[start])) {
        start += 1;
    }
    return str_slice(text, start, text.length);
}

Str nasm_lower(Arena *arena, Str text) {
    char *lower = arena_alloc(arena, text.length + 1);
    for (size_t i = 0; i < text.length; i++) {
        char c = text.data[i];
        lower[i] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    }
    return (Str){ lower, text.length };
}

bool nasm_equal_ignoring_case(Str a, Str b) {
    if (a.length != b.length) {
        return false;
    }
    for (size_t i = 0; i < a.length; i++) {
        char x = a.data[i];
        char y = b.data[i];
        if ((x >= 'A' && x <= 'Z' ? x + 32 : x) != (y >= 'A' && y <= 'Z' ? y + 32 : y)) {
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------ strings */

bool nasm_string_end(Str text, size_t start, size_t *end, Error *error) {
    char quote = text.data[start];
    size_t at = start + 1;
    while (at < text.length) {
        if (quote == '`' && text.data[at] == '\\') {
            at += 2;
            continue;
        }
        if (text.data[at] == quote) {
            *end = at + 1;
            return true;
        }
        at += 1;
    }
    Arena scratch;
    arena_init(&scratch, 1024);
    Str rest = str_slice(text, start, text.length);
    error_set(error, "string nao terminada: %.*s", STR_PRINT(nasm_quote(&scratch, rest)));
    arena_free(&scratch);
    return false;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') {
        return (c | 0x20) - 'a' + 10;
    }
    return -1;
}

/* One escape of a `...` string, after the backslash: appends its bytes and returns how many
   characters of `body` it used, starting at `at` (the character after the backslash). */
static size_t decode_escape(StrBuilder *out, Str body, size_t at) {
    char e = body.data[at];
    static const char simple_from[] = "ntrabfve\\'\"`?";
    static const char simple_to[] = { 10, 9, 13, 7, 8, 12, 11, 27, 92, 39, 34, 96, 63 };
    const char *simple = strchr(simple_from, e);
    if (simple != nullptr && e != '\0') {
        str_builder_append_char(out, simple_to[simple - simple_from]);
        return 1;
    }
    if (e >= '0' && e <= '7') {
        /* Up to three octal digits in all; only the low byte is kept. */
        size_t end = at + 1;
        int value = e - '0';
        while (end < body.length && end < at + 3 && body.data[end] >= '0' && body.data[end] <= '7') {
            value = value * 8 + (body.data[end] - '0');
            end += 1;
        }
        str_builder_append_char(out, (char)(value & 0xFF));
        return end - at;
    }
    if (e == 'x') {
        size_t end = at + 1;
        int value = 0;
        while (end < body.length && end < at + 3 && hex_digit(body.data[end]) >= 0) {
            value = value * 16 + hex_digit(body.data[end]);
            end += 1;
        }
        str_builder_append_char(out, (char)value);
        return end - at;
    }
    if (e == 'u' || e == 'U') {
        size_t digits = e == 'u' ? 4 : 8;
        uint32_t code_point = 0;
        size_t end = at + 1;
        while (end < body.length && end < at + 1 + digits && hex_digit(body.data[end]) >= 0) {
            code_point = code_point * 16 + (uint32_t)hex_digit(body.data[end]);
            end += 1;
        }
        str_builder_append_utf8(out, code_point);
        return end - at;
    }
    /* Not an escape NASM knows: both characters stay. */
    str_builder_append_char(out, '\\');
    str_builder_append_char(out, e);
    return 1;
}

Str nasm_string_decode(Arena *arena, Str token) {
    Str body = str_slice(token, 1, token.length - 1);
    if (token.data[0] != '`') {
        return body;
    }
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < body.length) {
        if (body.data[at] != '\\' || at + 1 >= body.length) {
            str_builder_append_char(&out, body.data[at]);
            at += 1;
            continue;
        }
        at += 1 + decode_escape(&out, body, at + 1);
    }
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ lines */

/* The length of the line break at text[at], or 0 when there is none there. */
static size_t line_break_length(Str text, size_t at) {
    unsigned char c = (unsigned char)text.data[at];
    if (c == '\r') {
        return at + 1 < text.length && text.data[at + 1] == '\n' ? 2 : 1;
    }
    if (c == '\n' || c == '\v' || c == '\f' || (c >= 0x1C && c <= 0x1E)) {
        return 1;
    }
    /* U+0085, U+2028 and U+2029 break lines too once the text is decoded. */
    if (c == 0xC2 && at + 1 < text.length && (unsigned char)text.data[at + 1] == 0x85) {
        return 2;
    }
    if (c == 0xE2 && at + 2 < text.length && (unsigned char)text.data[at + 1] == 0x80
        && ((unsigned char)text.data[at + 2] == 0xA8 || (unsigned char)text.data[at + 2] == 0xA9)) {
        return 3;
    }
    return 0;
}

bool nasm_next_line(Str text, size_t *at, Str *line) {
    if (*at >= text.length) {
        return false;
    }
    size_t start = *at;
    size_t end = start;
    size_t break_length = 0;
    while (end < text.length && (break_length = line_break_length(text, end)) == 0) {
        end += 1;
    }
    *line = str_slice(text, start, end);
    *at = end + break_length;
    return true;
}

void nasm_line_reader_init(NasmLineReader *reader, Str text) {
    *reader = (NasmLineReader){ .text = text, .at = 0, .line_number = 0 };
}

bool nasm_next_logical_line(Arena *arena, NasmLineReader *reader, NasmLogicalLine *line) {
    Str raw;
    if (!nasm_next_line(reader->text, &reader->at, &raw)) {
        return false;
    }
    reader->line_number += 1;
    line->first_line = reader->line_number;
    Str code = nasm_trim_end(nasm_strip_comment(raw));
    if (!str_ends_with(code, STR_LIT("\\"))) {
        line->code = code;
        return true;
    }

    StrBuilder joined;
    str_builder_init(&joined, arena);
    str_builder_append(&joined, str_slice(code, 0, code.length - 1));
    while (nasm_next_line(reader->text, &reader->at, &raw)) {
        reader->line_number += 1;
        code = nasm_trim_end(nasm_strip_comment(raw));
        str_builder_append_char(&joined, ' ');
        if (!str_ends_with(code, STR_LIT("\\"))) {
            str_builder_append(&joined, code);
            break;
        }
        str_builder_append(&joined, str_slice(code, 0, code.length - 1));
    }
    line->code = str_builder_result(&joined);
    return true;
}

/* ------------------------------------------------------------------ quoting for messages */

/* The quote Python's repr picks: ' unless the text has a ' and no ". */
static char quote_for(Str text) {
    bool has_single = memchr(text.data, '\'', text.length) != nullptr;
    bool has_double = memchr(text.data, '"', text.length) != nullptr;
    return has_single && !has_double ? '"' : '\'';
}

/* Appends one ASCII byte as repr shows it; false when it is not ASCII. */
static bool append_ascii_escaped(StrBuilder *out, unsigned char c, char quote) {
    if (c == (unsigned char)quote || c == '\\') {
        str_builder_append_char(out, '\\');
        str_builder_append_char(out, (char)c);
    } else if (c == '\t') {
        str_builder_append(out, STR_LIT("\\t"));
    } else if (c == '\n') {
        str_builder_append(out, STR_LIT("\\n"));
    } else if (c == '\r') {
        str_builder_append(out, STR_LIT("\\r"));
    } else if (c < 0x20 || c == 0x7F) {
        str_builder_append_format(out, "\\x%02x", c);
    } else if (c < 0x80) {
        str_builder_append_char(out, (char)c);
    } else {
        return false;
    }
    return true;
}

Str nasm_quote(Arena *arena, Str text) {
    char quote = quote_for(text);
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append_char(&out, quote);
    for (size_t i = 0; i < text.length; i++) {
        unsigned char c = (unsigned char)text.data[i];
        if (append_ascii_escaped(&out, c, quote)) {
            continue;
        }
        /* U+0080..U+00A0 and U+00AD are not printable: repr writes them as \xNN. Other
           characters are kept as they are. */
        if (c == 0xC2 && i + 1 < text.length) {
            unsigned char next = (unsigned char)text.data[i + 1];
            if (next <= 0xA0 || next == 0xAD) {
                str_builder_append_format(&out, "\\x%02x", next);
                i += 1;
                continue;
            }
        }
        str_builder_append_char(&out, (char)c);
    }
    str_builder_append_char(&out, quote);
    return str_builder_result(&out);
}

Str nasm_quote_bytes(Arena *arena, Str bytes) {
    char quote = quote_for(bytes);
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append_char(&out, 'b');
    str_builder_append_char(&out, quote);
    for (size_t i = 0; i < bytes.length; i++) {
        unsigned char c = (unsigned char)bytes.data[i];
        if (!append_ascii_escaped(&out, c, quote)) {
            str_builder_append_format(&out, "\\x%02x", c);
        }
    }
    str_builder_append_char(&out, quote);
    return str_builder_result(&out);
}
