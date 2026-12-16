/*
 * docs/c_prototype.c — reading a prototype. See c_prototype.h.
 *
 * Each regular expression of parse_proto became a scanning function named after the shape it
 * finds. Where the expression could match in more than one way (a greedy ".*" before a
 * parenthesis picks the last one that fits, a lazy one the first), the function tries the
 * positions in the same order, so both versions read every prototype the same way.
 */
#include "docs/c_prototype.h"

#include "docs/c_text.h"
#include "docs/text.h"

/* Annotation macros written as calls; the call goes with them. */
static const char *const ATTRIBUTE_CALLS[] = {
    "SDL_ACQUIRE", "SDL_RELEASE", "SDL_TRY_ACQUIRE", "SDL_ACQUIRE_SHARED", "SDL_RELEASE_SHARED",
    "SDL_TRY_ACQUIRE_SHARED", "SDL_RELEASE_GENERIC", "SDL_ALLOC_SIZE", "SDL_ALLOC_SIZE2",
    "SDL_PRINTF_VARARG_FUNC", "SDL_PRINTF_VARARG_FUNCV", "SDL_WPRINTF_VARARG_FUNC",
    "SDL_SCANF_VARARG_FUNC", "SDL_SCANF_VARARG_FUNCV", "SDL_WPRINTF_VARARG_FUNCV",
    "SDL_DEPRECATED", "__attribute__",
};

static const char *const INLINE_WORDS[] = {
    "SDL_FORCE_INLINE", "static", "inline", "__inline", "FORCEINLINE",
};

/* Words dropped from a return type. */
static const char *const STORAGE_WORDS[] = {
    "SDL_FORCE_INLINE", "static", "inline", "__inline", "FORCEINLINE", "extern", "SDL_DECLSPEC",
    "SDLCALL", "WINAPI", "WINUSERAPI", "WINBASEAPI", "APIENTRY",
};

static bool is_word(char c) {
    return str_is_word_char(c);
}

static bool is_identifier_start(char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool char_at(Str text, size_t at, char c) {
    return at < text.length && text.data[at] == c;
}

static bool is_attribute_call(Str word) {
    return docs_c_is_listed(ATTRIBUTE_CALLS, sizeof ATTRIBUTE_CALLS / sizeof ATTRIBUTE_CALLS[0],
                            word);
}

/* Every whole word of `words` replaced by one space. */
static Str replace_words(Arena *arena, Str text, const char *const *words, size_t count) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        if (docs_c_is_word_start(text, at)) {
            size_t end = docs_c_skip_word(text, at);
            str_builder_append(&out, docs_c_is_listed(words, count, str_slice(text, at, end))
                                         ? STR_LIT(" ")
                                         : str_slice(text, at, end));
            at = end;
            continue;
        }
        str_builder_append_char(&out, text.data[at]);
        at += 1;
    }
    return str_builder_result(&out);
}

static bool has_word(Str text, const char *const *words, size_t count) {
    for (size_t at = 0; at < text.length; at++) {
        if (docs_c_is_word_start(text, at)
            && docs_c_is_listed(words, count, str_slice(text, at, docs_c_skip_word(text, at)))) {
            return true;
        }
    }
    return false;
}

/* Where the "(...)" that starts at `open` ends, past its ')'; one level of nested parentheses
   is allowed, as in the Python expression. 0 when it does not close that way. */
static size_t call_end(Str text, size_t open) {
    size_t at = open + 1;
    while (at < text.length) {
        char c = text.data[at];
        if (c == ')') {
            return at + 1;
        }
        if (c == '(') {
            at += 1;
            while (at < text.length && text.data[at] != '(' && text.data[at] != ')') {
                at += 1;
            }
            if (!char_at(text, at, ')')) {
                return 0;
            }
        }
        at += 1;
    }
    return 0;
}

/* Without the annotation macros written as calls: "SDL_ALLOC_SIZE(1)" becomes one space. */
static Str remove_attribute_calls(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        if (docs_c_is_word_start(text, at)) {
            size_t end = docs_c_skip_word(text, at);
            size_t open = docs_c_skip_spaces(text, end);
            size_t close = char_at(text, open, '(') && is_attribute_call(str_slice(text, at, end))
                               ? call_end(text, open)
                               : 0;
            str_builder_append(&out, close > 0 ? STR_LIT(" ") : str_slice(text, at, end));
            at = close > 0 ? close : end;
            continue;
        }
        str_builder_append_char(&out, text.data[at]);
        at += 1;
    }
    return str_builder_result(&out);
}

/* After an array name at `at`: "[...]" one or more times up to the end, white space allowed
   only before the first. */
static bool brackets_to_end(Str text, size_t at) {
    at = docs_c_skip_spaces(text, at);
    if (!char_at(text, at, '[')) {
        return false;
    }
    while (char_at(text, at, '[')) {
        while (at < text.length && text.data[at] != ']') {
            at += 1;
        }
        if (at == text.length) {
            return false;
        }
        at += 1;
    }
    return at == text.length;
}

static DocsParameter read_parameter(Arena *arena, Str text, size_t index) {
    Str name;
    if (docs_c_find_function_pointer(text, false, &name)) {
        return (DocsParameter){ text, name };
    }
    for (size_t at = 0; at < text.length; at++) {
        size_t end = docs_c_identifier_end(text, at);
        if (end > at && brackets_to_end(text, end)) {
            Str element = docs_text_strip(str_slice(text, 0, at));
            return (DocsParameter){ str_format(arena, "%.*s *", STR_PRINT(element)),
                                    str_slice(text, at, end) };
        }
    }
    size_t start = text.length;
    while (start > 0 && is_word(text.data[start - 1])) {
        start -= 1;
    }
    if (start > 0 && start < text.length && is_identifier_start(text.data[start])
        && (text.data[start - 1] == '*' || docs_text_is_space((uint8_t)text.data[start - 1]))) {
        Str type = docs_text_strip(str_slice(text, 0, start));
        static const char *const NOT_TYPES[] = { "const", "unsigned", "signed" };
        if (type.length > 0 && !docs_c_is_listed(NOT_TYPES, 3, type)) {
            return (DocsParameter){ type, str_slice(text, start, text.length) };
        }
    }
    return (DocsParameter){ text, str_format(arena, "arg%zu", index + 1) };
}

/* The tail after the parameters' ')' at `close`: white space, an optional ';', white space. */
static bool is_declaration_end(Str text, size_t close) {
    size_t at = docs_c_skip_spaces(text, close + 1);
    if (char_at(text, at, ';')) {
        at = docs_c_skip_spaces(text, at + 1);
    }
    return at == text.length;
}

bool docs_prototype_parse(Arena *arena, Str code, DocsPrototype *prototype) {
    code = docs_c_remove_directives(arena, docs_c_strip_comments(arena, code), false);
    for (size_t i = 0; i < code.length; i++) {
        if (code.data[i] == ';' || code.data[i] == '{') {
            code = str_slice(code, 0, i);
            break;
        }
    }
    code = remove_attribute_calls(arena, docs_c_collapse(arena, code));

    size_t close = code.length;
    while (close > 0 && code.data[close - 1] != ')') {
        close -= 1;
    }
    if (close == 0 || !is_declaration_end(code, close - 1)) {
        return false;
    }
    close -= 1;
    size_t name = 0;
    size_t open = 0;
    for (; name < close; name++) {
        if (!docs_c_is_word_start(code, name) || !is_identifier_start(code.data[name])) {
            continue;
        }
        open = docs_c_skip_spaces(code, docs_c_skip_word(code, name));
        if (char_at(code, open, '(') && open < close) {
            break;
        }
    }
    if (name >= close || docs_text_is_blank(str_slice(code, 0, name))) {
        return false;
    }
    Str return_type = str_slice(code, 0, name);
    prototype->is_inline = has_word(return_type, INLINE_WORDS,
                                    sizeof INLINE_WORDS / sizeof INLINE_WORDS[0]);
    prototype->return_type = docs_c_collapse(
        arena,
        replace_words(arena, return_type, STORAGE_WORDS,
                      sizeof STORAGE_WORDS / sizeof STORAGE_WORDS[0]));
    prototype->name = str_slice(code, name, docs_c_skip_word(code, name));
    prototype->is_variadic = false;
    vec_init(&prototype->parameters, arena, sizeof(DocsParameter));
    Vec parts = docs_c_split_top(arena, str_slice(code, open + 1, close), ',');
    for (size_t i = 0; i < parts.count; i++) {
        Str part = *(Str *)vec_at(&parts, i);
        if (str_equal(part, STR_LIT("void"))) {
            continue;
        }
        if (str_equal(part, STR_LIT("..."))) {
            prototype->is_variadic = true;
            continue;
        }
        *(DocsParameter *)vec_push(&prototype->parameters) = read_parameter(arena, part, i);
    }
    return true;
}
