/*
 * docs/c_text.c — the text of C declarations. See c_text.h.
 */
#include "docs/c_text.h"

#include "docs/text.h"

static bool is_word(char c) {
    return str_is_word_char(c);
}

static bool is_identifier_start(char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool char_at(Str text, size_t at, char c) {
    return at < text.length && text.data[at] == c;
}

size_t docs_c_skip_spaces(Str text, size_t at) {
    size_t length;
    while (at < text.length && (length = docs_text_space_length(text, at)) > 0) {
        at += length;
    }
    return at;
}

size_t docs_c_skip_word(Str text, size_t at) {
    while (at < text.length && is_word(text.data[at])) {
        at += 1;
    }
    return at;
}

size_t docs_c_identifier_end(Str text, size_t at) {
    return at < text.length && is_identifier_start(text.data[at]) ? docs_c_skip_word(text, at) : at;
}

bool docs_c_is_word_start(Str text, size_t at) {
    return at < text.length && is_word(text.data[at]) && (at == 0 || !is_word(text.data[at - 1]));
}

bool docs_c_is_listed(const char *const *words, size_t count, Str word) {
    for (size_t i = 0; i < count; i++) {
        if (str_equal(str_from_cstr(words[i]), word)) {
            return true;
        }
    }
    return false;
}

Str docs_c_collapse(Arena *arena, Str text) {
    return docs_text_strip(docs_text_replace_spaces(arena, text, STR_LIT(" ")));
}

Vec docs_c_split_top(Arena *arena, Str text, char separator) {
    Vec parts;
    vec_init(&parts, arena, sizeof(Str));
    int depth = 0;
    size_t start = 0;
    for (size_t i = 0; i <= text.length; i++) {
        char c = i < text.length ? text.data[i] : separator;
        if (c == '(' || c == '[' || c == '{') {
            depth += 1;
        } else if (c == ')' || c == ']' || c == '}') {
            depth -= 1;
        }
        if (c == separator && (depth == 0 || i == text.length)) {
            Str part = docs_text_strip(str_slice(text, start, i));
            if (part.length > 0) {
                *(Str *)vec_push(&parts) = part;
            }
            start = i + 1;
        }
    }
    return parts;
}

Str docs_c_strip_comments(Arena *arena, Str code) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < code.length) {
        Str rest = str_slice(code, at, code.length);
        size_t close;
        if (str_starts_with(rest, STR_LIT("/*"))
            && str_find(str_slice(rest, 2, rest.length), STR_LIT("*/"), &close)) {
            str_builder_append_char(&out, ' ');
            at += 2 + close + 2;
        } else if (str_starts_with(rest, STR_LIT("//"))) {
            str_builder_append_char(&out, ' ');
            while (at < code.length && code.data[at] != '\n') {
                at += 1;
            }
        } else {
            str_builder_append_char(&out, code.data[at]);
            at += 1;
        }
    }
    return str_builder_result(&out);
}

Str docs_c_remove_directives(Arena *arena, Str code, bool keeps_continued) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t copied = 0;
    size_t line = 0;
    while (line <= code.length) {
        size_t hash = docs_c_skip_spaces(code, line);
        size_t end = hash;
        while (end < code.length && code.data[end] != '\n') {
            end += 1;
        }
        if (char_at(code, hash, '#') && !(keeps_continued && code.data[end - 1] == '\\')) {
            str_builder_append(&out, str_slice(code, copied, line));
            copied = end;
            line = end + 1;
            continue;
        }
        while (line < code.length && code.data[line] != '\n') {
            line += 1;
        }
        line += 1;
    }
    str_builder_append(&out, str_slice(code, copied, code.length));
    return str_builder_result(&out);
}

/* "(SDLCALL *name)(...)" starting at the '(' `open`, up to the end of `text`: true with the
   name. `words_need_space` selects TypeDB's form, "( WORD WORD *name)", over the parameter's
   form, "( WORD *name)". */
static bool function_pointer_at(Str text, size_t open, bool words_need_space, Str *name) {
    size_t at = docs_c_skip_spaces(text, open + 1);
    if (words_need_space) {
        while (at < text.length && is_word(text.data[at])) {
            size_t end = docs_c_skip_word(text, at);
            size_t next = docs_c_skip_spaces(text, end);
            if (next == end) {
                return false;
            }
            at = next;
        }
    } else {
        at = docs_c_skip_spaces(text, docs_c_skip_word(text, at));
    }
    if (!char_at(text, at, '*')) {
        return false;
    }
    at = docs_c_skip_spaces(text, at + 1);
    size_t end = docs_c_identifier_end(text, at);
    if (end == at) {
        return false;
    }
    *name = str_slice(text, at, end);
    at = docs_c_skip_spaces(text, end);
    if (!char_at(text, at, ')')) {
        return false;
    }
    at = docs_c_skip_spaces(text, at + 1);
    return char_at(text, at, '(') && at + 1 < text.length && text.data[text.length - 1] == ')';
}

bool docs_c_find_function_pointer(Str text, bool words_need_space, Str *name) {
    for (size_t open = text.length; open-- > 0;) {
        if (text.data[open] == '(' && function_pointer_at(text, open, words_need_space, name)) {
            return true;
        }
    }
    return false;
}
