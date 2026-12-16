/*
 * docs/text.c — Python's white space rules on UTF-8 text. See text.h.
 */
#include "docs/text.h"

#include "docs/unicode61.h"

bool docs_text_is_space(uint32_t code) {
    return (code >= 0x09 && code <= 0x0D) || (code >= 0x1C && code <= 0x20) || code == 0x85
           || code == 0xA0 || code == 0x1680 || (code >= 0x2000 && code <= 0x200A)
           || code == 0x2028 || code == 0x2029 || code == 0x202F || code == 0x205F
           || code == 0x3000;
}

size_t docs_text_space_length(Str text, size_t at) {
    if (at >= text.length) {
        return 0;
    }
    size_t next = at;
    return docs_text_is_space(docs_read_utf8(text, &next)) ? next - at : 0;
}

/* Where the character that ends just before `end` starts. */
static size_t previous_char(Str text, size_t end) {
    size_t at = end - 1;
    while (at > 0 && ((uint8_t)text.data[at] & 0xC0) == 0x80) {
        at -= 1;
    }
    return at;
}

Str docs_text_lstrip(Str text) {
    size_t begin = 0;
    size_t length;
    while (begin < text.length && (length = docs_text_space_length(text, begin)) > 0) {
        begin += length;
    }
    return str_slice(text, begin, text.length);
}

Str docs_text_rstrip(Str text) {
    size_t end = text.length;
    while (end > 0) {
        size_t start = previous_char(text, end);
        if (docs_text_space_length(text, start) != end - start) {
            break;
        }
        end = start;
    }
    return str_slice(text, 0, end);
}

Str docs_text_strip(Str text) {
    return docs_text_rstrip(docs_text_lstrip(text));
}

bool docs_text_is_blank(Str text) {
    return docs_text_lstrip(text).length == 0;
}

Str docs_text_replace_spaces(Arena *arena, Str text, Str replacement) {
    StrBuilder out;
    str_builder_init(&out, arena);
    bool changed = false;
    size_t at = 0;
    while (at < text.length) {
        size_t length = docs_text_space_length(text, at);
        if (length == 0) {
            str_builder_append_char(&out, text.data[at]);
            at += 1;
            continue;
        }
        size_t begin = at;
        while (at < text.length && (length = docs_text_space_length(text, at)) > 0) {
            at += length;
        }
        changed = changed || !str_equal(str_slice(text, begin, at), replacement);
        str_builder_append(&out, replacement);
    }
    return changed ? str_builder_result(&out) : text;
}

Str docs_text_replace(Arena *arena, Str text, Str old, Str new) {
    size_t found;
    if (old.length == 0 || !str_find(text, old, &found)) {
        return text;
    }
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (str_find(str_slice(text, at, text.length), old, &found)) {
        str_builder_append(&out, str_slice(text, at, at + found));
        str_builder_append(&out, new);
        at += found + old.length;
    }
    str_builder_append(&out, str_slice(text, at, text.length));
    return str_builder_result(&out);
}

Str docs_text_strip_tags(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        if (text.data[at] == '<') {
            size_t close = at + 1;
            while (close < text.length && text.data[close] != '>') {
                close += 1;
            }
            if (close < text.length && close > at + 1) {
                at = close + 1;
                continue;
            }
        }
        str_builder_append_char(&out, text.data[at]);
        at += 1;
    }
    return str_builder_result(&out);
}
