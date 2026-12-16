/*
 * docs/c_types.c — type declarations and layouts. See c_types.h.
 *
 * Each regular expression of callgen.py became a scanning function named after the shape it
 * finds. Where the expression could match in more than one way (a greedy ".*" before a
 * parenthesis picks the last one that fits, a lazy one the first), the function tries the
 * positions in the same order, so both versions read every declaration the same way.
 */
#include "docs/c_types.h"

#include <stdlib.h>
#include <string.h>

#include "docs/c_text.h"
#include "docs/text.h"

/* Words that say nothing about a type's layout: qualifiers, storage, calling conventions and
   the annotation macros of the SDL and Win32 headers. */
static const char *const DECORATIONS[] = {
    "extern", "static", "inline", "const", "volatile", "restrict", "__restrict", "SDLCALL",
    "SDL_DECLSPEC", "DECLSPEC", "struct", "union", "enum", "SDL_NORETURN", "SDL_MALLOC",
    "SDL_ANALYZER_NORETURN", "WINAPI", "APIENTRY", "CALLBACK", "WINUSERAPI", "WINBASEAPI", "_In_",
    "_Out_", "_In_opt_", "_Out_opt_", "_Inout_", "_Inout_opt_", "__stdcall", "__cdecl",
    "SDL_PRINTF_FORMAT_STRING", "SDL_SCANF_FORMAT_STRING", "SDL_WPRINTF_FORMAT_STRING",
    "SDL_OUT_BYTECAP", "SDL_INOUT_Z_CAP", "SDL_OUT_Z_CAP", "SDL_OUT_CAP", "SDL_IN_BYTECAP",
};

static const DocsScalar STANDARD_SCALARS[] = {
    { "void", 0, DOCS_TYPE_VOID, false },
    { "bool", 1, DOCS_TYPE_INTEGER, false },
    { "_Bool", 1, DOCS_TYPE_INTEGER, false },
    { "char", 1, DOCS_TYPE_INTEGER, true },
    { "signed char", 1, DOCS_TYPE_INTEGER, true },
    { "unsigned char", 1, DOCS_TYPE_INTEGER, false },
    { "short", 2, DOCS_TYPE_INTEGER, true },
    { "unsigned short", 2, DOCS_TYPE_INTEGER, false },
    { "int", 4, DOCS_TYPE_INTEGER, true },
    { "unsigned", 4, DOCS_TYPE_INTEGER, false },
    { "unsigned int", 4, DOCS_TYPE_INTEGER, false },
    { "long", 8, DOCS_TYPE_INTEGER, true },
    { "unsigned long", 8, DOCS_TYPE_INTEGER, false },
    { "long long", 8, DOCS_TYPE_INTEGER, true },
    { "unsigned long long", 8, DOCS_TYPE_INTEGER, false },
    { "float", 4, DOCS_TYPE_FLOAT, true },
    { "double", 8, DOCS_TYPE_FLOAT, true },
    { "size_t", 8, DOCS_TYPE_INTEGER, false },
    { "ssize_t", 8, DOCS_TYPE_INTEGER, true },
    { "intptr_t", 8, DOCS_TYPE_INTEGER, true },
    { "uintptr_t", 8, DOCS_TYPE_INTEGER, false },
    { "ptrdiff_t", 8, DOCS_TYPE_INTEGER, true },
    { "wchar_t", 4, DOCS_TYPE_INTEGER, true },
    { "int8_t", 1, DOCS_TYPE_INTEGER, true },
    { "uint8_t", 1, DOCS_TYPE_INTEGER, false },
    { "int16_t", 2, DOCS_TYPE_INTEGER, true },
    { "uint16_t", 2, DOCS_TYPE_INTEGER, false },
    { "int32_t", 4, DOCS_TYPE_INTEGER, true },
    { "uint32_t", 4, DOCS_TYPE_INTEGER, false },
    { "int64_t", 8, DOCS_TYPE_INTEGER, true },
    { "uint64_t", 8, DOCS_TYPE_INTEGER, false },
    { "Uint8", 1, DOCS_TYPE_INTEGER, false },
    { "Sint8", 1, DOCS_TYPE_INTEGER, true },
    { "Uint16", 2, DOCS_TYPE_INTEGER, false },
    { "Sint16", 2, DOCS_TYPE_INTEGER, true },
    { "Uint32", 4, DOCS_TYPE_INTEGER, false },
    { "Sint32", 4, DOCS_TYPE_INTEGER, true },
    { "Uint64", 8, DOCS_TYPE_INTEGER, false },
    { "Sint64", 8, DOCS_TYPE_INTEGER, true },
    { "va_list", 8, DOCS_TYPE_POINTER, false },
    { "time_t", 8, DOCS_TYPE_INTEGER, true },
    { "off_t", 8, DOCS_TYPE_INTEGER, true },
    { "FILE", 0, DOCS_TYPE_UNKNOWN, false },
};

/* How deep typedefs and nested structs are followed before a type counts as unknown. */
constexpr int MAX_DEPTH = 12;

typedef struct {
    bool is_union;
    Str body;                   /* between the braces */
} Record;

static bool is_word(char c) {
    return str_is_word_char(c);
}

static bool is_identifier_start(char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool char_at(Str text, size_t at, char c) {
    return at < text.length && text.data[at] == c;
}

static size_t count_char(Str text, char c) {
    size_t count = 0;
    for (size_t i = 0; i < text.length; i++) {
        count += text.data[i] == c;
    }
    return count;
}

static Str without_char(Arena *arena, Str text, char c) {
    StrBuilder out;
    str_builder_init(&out, arena);
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] != c) {
            str_builder_append_char(&out, text.data[i]);
        }
    }
    return str_builder_result(&out);
}

static bool is_decoration(Str word) {
    return docs_c_is_listed(DECORATIONS, sizeof DECORATIONS / sizeof DECORATIONS[0], word);
}

/* ------------------------------------------------------------------ reading declarations */

void docs_types_init(DocsTypes *types, Arena *arena, const DocsScalar *extra, size_t extra_count) {
    types->arena = arena;
    map_init(&types->scalars, arena);
    map_init(&types->aliases, arena);
    map_init(&types->records, arena);
    map_init(&types->resolved, arena);
    for (size_t i = 0; i < sizeof STANDARD_SCALARS / sizeof STANDARD_SCALARS[0]; i++) {
        map_put(&types->scalars, str_from_cstr(STANDARD_SCALARS[i].name),
                (void *)&STANDARD_SCALARS[i]);
    }
    for (size_t i = 0; i < extra_count; i++) {
        map_put(&types->scalars, str_from_cstr(extra[i].name), (void *)&extra[i]);
    }
}

static void put_alias(DocsTypes *types, Str name, Str type, bool replaces) {
    if (!replaces && map_get(&types->aliases, name) != nullptr) {
        return;
    }
    Str *stored = arena_alloc(types->arena, sizeof(Str));
    *stored = type;
    map_put(&types->aliases, name, stored);
}

static void put_record(DocsTypes *types, Str tag, bool is_union, Str body, bool replaces) {
    if (!replaces && map_get(&types->records, tag) != nullptr) {
        return;
    }
    Record *record = arena_alloc(types->arena, sizeof(Record));
    *record = (Record){ is_union, body };
    map_put(&types->records, tag, record);
}

/* "struct", "union" or "enum" at the start of `text`; empty when none. */
static Str record_keyword(Str text, bool takes_enum) {
    static const char *const KEYWORDS[] = { "struct", "union", "enum" };
    for (size_t i = 0; i < (takes_enum ? 3u : 2u); i++) {
        if (str_starts_with(text, str_from_cstr(KEYWORDS[i]))) {
            return str_from_cstr(KEYWORDS[i]);
        }
    }
    return STR_LIT("");
}

static size_t last_index_of(Str text, char c, size_t after) {
    for (size_t at = text.length; at-- > after;) {
        if (text.data[at] == c) {
            return at;
        }
    }
    return text.length;
}

/* "struct Tag { ... } Name, *PName" (or union, enum). */
static bool read_record_typedef(DocsTypes *types, Str body) {
    Arena *arena = types->arena;
    Str keyword = record_keyword(body, true);
    if (keyword.length == 0) {
        return false;
    }
    size_t at = docs_c_skip_spaces(body, keyword.length);
    size_t tag_end = docs_c_identifier_end(body, at);
    Str tag = str_slice(body, at, tag_end);
    at = docs_c_skip_spaces(body, tag_end);
    if (!char_at(body, at, '{')) {
        return false;
    }
    size_t close = last_index_of(body, '}', at + 1);
    if (close == body.length) {
        return false;
    }
    Str inner = str_slice(body, at + 1, close);
    Str list = str_slice(body, docs_c_skip_spaces(body, close + 1), body.length);
    Vec names = docs_c_split_top(arena, list, ',');
    bool is_enum = str_equal(keyword, STR_LIT("enum"));
    for (size_t i = 0; i < names.count; i++) {
        Str written = *(Str *)vec_at(&names, i);
        bool is_pointer = count_char(written, '*') > 0;
        Str name = docs_text_strip(without_char(arena, written, '*'));
        if (name.length == 0 || docs_c_identifier_end(name, 0) != name.length) {
            continue;
        }
        if (is_enum) {
            put_alias(types, name, is_pointer ? STR_LIT("void *") : STR_LIT("int"), true);
            continue;
        }
        Str key = tag.length > 0 ? tag : name;
        put_record(types, key, str_equal(keyword, STR_LIT("union")), inner, true);
        put_alias(types, name,
                  str_format(arena, "%.*s %.*s%s", STR_PRINT(keyword), STR_PRINT(key),
                             is_pointer ? " *" : ""),
                  true);
    }
    return true;
}

/* "TYPE NAME[N]": an array typedef, passed as a pointer. */
static bool read_array_typedef(DocsTypes *types, Str body) {
    for (size_t at = 0; at < body.length; at++) {
        size_t end = docs_c_identifier_end(body, at);
        if (end == at) {
            continue;
        }
        size_t next = docs_c_skip_spaces(body, end);
        if (!char_at(body, next, '[')) {
            continue;
        }
        next = docs_c_skip_spaces(body, docs_c_skip_word(body, docs_c_skip_spaces(body, next + 1)));
        if (char_at(body, next, ']') && next + 1 == body.length) {
            Str element = docs_text_strip(str_slice(body, 0, at));
            put_alias(types, str_slice(body, at, end),
                      str_format(types->arena, "%.*s *", STR_PRINT(element)), true);
            return true;
        }
    }
    return false;
}

static void read_typedef(DocsTypes *types, Str body) {
    body = docs_c_collapse(types->arena, body);
    Str name;
    if (read_record_typedef(types, body)) {
        return;
    }
    if (docs_c_find_function_pointer(body, true, &name)) {
        put_alias(types, name, STR_LIT("void *"), true);
        return;
    }
    if (read_array_typedef(types, body)) {
        return;
    }
    size_t start = body.length;
    while (start > 0 && is_word(body.data[start - 1])) {
        start -= 1;
    }
    while (start < body.length && !is_identifier_start(body.data[start])) {
        start += 1;
    }
    Str type = docs_text_strip(str_slice(body, 0, start));
    if (start < body.length && type.length > 0) {
        put_alias(types, str_slice(body, start, body.length), type, false);
    }
}

/* "struct Tag { ... }" outside a typedef. */
static void read_record(DocsTypes *types, Str text) {
    text = docs_c_collapse(types->arena, text);
    Str keyword = record_keyword(text, false);
    if (keyword.length == 0) {
        return;
    }
    size_t at = docs_c_skip_spaces(text, keyword.length);
    size_t end = docs_c_identifier_end(text, at);
    if (at == keyword.length || end == at) {
        return;
    }
    size_t open = docs_c_skip_spaces(text, end);
    size_t close = last_index_of(text, '}', open + 1);
    if (char_at(text, open, '{') && close < text.length) {
        put_record(types, str_slice(text, at, end), str_equal(keyword, STR_LIT("union")),
                   str_slice(text, open + 1, close), false);
    }
}

/* Where the statement starting at `start` ends: its ';' outside braces and parentheses. */
static size_t statement_end(Str code, size_t start) {
    int depth = 0;
    for (size_t at = start; at < code.length; at++) {
        char c = code.data[at];
        if (c == '{' || c == '(') {
            depth += 1;
        } else if (c == '}' || c == ')') {
            depth -= 1;
        } else if (c == ';' && depth == 0) {
            return at;
        }
    }
    return code.length;
}

/* Where the next "typedef" or "struct|union TAG {" starts in `code`; false when none.
   `is_typedef` tells which. */
static bool find_declaration(Str code, size_t *start, bool *is_typedef) {
    for (size_t at = 0; at < code.length; at++) {
        if (!docs_c_is_word_start(code, at)) {
            continue;
        }
        size_t end = docs_c_skip_word(code, at);
        Str word = str_slice(code, at, end);
        if (str_equal(word, STR_LIT("typedef"))) {
            *start = at;
            *is_typedef = true;
            return true;
        }
        if (str_equal(word, STR_LIT("struct")) || str_equal(word, STR_LIT("union"))) {
            size_t tag = docs_c_skip_spaces(code, end);
            size_t tag_end = docs_c_identifier_end(code, tag);
            if (tag > end && tag_end > tag
                && char_at(code, docs_c_skip_spaces(code, tag_end), '{')) {
                *start = at;
                *is_typedef = false;
                return true;
            }
        }
    }
    return false;
}

void docs_types_add_code(DocsTypes *types, Str code) {
    Arena *arena = types->arena;
    code = docs_c_remove_directives(arena, docs_c_strip_comments(arena, code), true);
    size_t from = 0;
    size_t found;
    bool is_typedef;
    while (from <= code.length
           && find_declaration(str_slice(code, from, code.length), &found, &is_typedef)) {
        size_t start = from + found;
        size_t end = statement_end(code, start);
        if (is_typedef) {
            read_typedef(types, docs_text_strip(str_slice(code, start + 7, end)));
        } else {
            read_record(types, docs_text_strip(str_slice(code, start, end)));
        }
        from = end + 1;
    }
}

/* ------------------------------------------------------------------ resolving */

static const DocsType *resolve(DocsTypes *types, Str text, int depth);

static DocsType *new_type(Arena *arena, DocsTypeKind kind, size_t size, size_t alignment,
                          bool is_signed) {
    DocsType *type = arena_alloc(arena, sizeof(DocsType));
    *type = (DocsType){
        .kind = kind, .size = size, .alignment = alignment, .is_signed = is_signed,
    };
    vec_init(&type->fields, arena, sizeof(DocsField));
    return type;
}

/* One declarator of a field list: its type as written and how many elements. */
typedef struct {
    Str type;
    size_t count;
} Declarator;

/* After a name: "[N]" groups, each maybe after white space; where they end. */
static size_t skip_dimensions(Str text, size_t at) {
    for (;;) {
        size_t open = docs_c_skip_spaces(text, at);
        if (!char_at(text, open, '[')) {
            return at;
        }
        size_t close = open + 1;
        while (close < text.length && text.data[close] != ']') {
            close += 1;
        }
        if (close == text.length) {
            return at;
        }
        at = close + 1;
    }
}

/* The product of the "[N]" sizes in `name` (1 for a size that is not a number). */
static size_t element_count(Str name) {
    size_t count = 1;
    size_t at = 0;
    while (at < name.length) {
        if (name.data[at] != '[') {
            at += 1;
            continue;
        }
        size_t close = at + 1;
        while (close < name.length && name.data[close] != ']') {
            close += 1;
        }
        if (close == name.length) {
            break;
        }
        Str size = docs_text_strip(str_slice(name, docs_c_skip_spaces(name, at + 1), close));
        bool is_hex = str_starts_with(size, STR_LIT("0x")) && size.length > 2;
        bool is_number = size.length > 0;
        for (size_t i = is_hex ? 2 : 0; i < size.length; i++) {
            char c = size.data[i];
            bool is_hex_letter = (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            is_number = is_number && ((c >= '0' && c <= '9') || (is_hex && is_hex_letter));
        }
        if (is_number) {
            char digits[32] = { 0 };
            memcpy(digits, size.data, size.length < 31 ? size.length : 31);
            count *= (size_t)strtoull(is_hex ? digits + 2 : digits, nullptr, is_hex ? 16 : 10);
        }
        at = close + 1;
    }
    return count;
}

/* The names after the first one: ", *b[2], c" from `at` to the end; false when the text
   does not end that way. */
static bool more_declarators_to_end(Str text, size_t at) {
    while (char_at(text, at, ',')) {
        size_t name = docs_c_skip_spaces(text, at + 1);
        while (char_at(text, name, '*')) {
            name += 1;
        }
        name = docs_c_skip_spaces(text, name);
        size_t end = docs_c_identifier_end(text, name);
        if (end == name) {
            return false;
        }
        at = skip_dimensions(text, end);
    }
    return at == text.length;
}

/* "int x, *y, z[4]" -> int ×1, int * ×1, int ×4. A bit-field counts as its type; a function
   pointer is a void *. A Vec of Declarator. */
static Vec read_declarators(Arena *arena, Str declaration) {
    Vec out;
    vec_init(&out, arena, sizeof(Declarator));
    StrBuilder plain;
    str_builder_init(&plain, arena);
    for (size_t at = 0; at < declaration.length;) {
        size_t digits = docs_c_skip_spaces(declaration, at + 1);
        if (declaration.data[at] == ':' && digits < declaration.length
            && declaration.data[digits] >= '0' && declaration.data[digits] <= '9') {
            while (digits < declaration.length && declaration.data[digits] >= '0'
                   && declaration.data[digits] <= '9') {
                digits += 1;
            }
            at = digits;
            continue;
        }
        str_builder_append_char(&plain, declaration.data[at]);
        at += 1;
    }
    Str decl = str_builder_result(&plain);
    Str ignored;
    if (docs_c_find_function_pointer(decl, false, &ignored)) {
        *(Declarator *)vec_push(&out) = (Declarator){ STR_LIT("void *"), 1 };
        return out;
    }
    for (size_t first = 0; first < decl.length; first++) {
        size_t end = docs_c_identifier_end(decl, first);
        if (end == first) {
            continue;
        }
        size_t first_end = skip_dimensions(decl, end);
        size_t rest = docs_c_skip_spaces(decl, first_end);
        if (!more_declarators_to_end(decl, rest)) {
            continue;
        }
        Str base = docs_text_strip(str_slice(decl, 0, first));
        size_t base_stars = count_char(base, '*');
        Str base_type = docs_text_strip(without_char(arena, base, '*'));
        Vec names;
        vec_init(&names, arena, sizeof(Str));
        *(Str *)vec_push(&names) = str_slice(decl, first, first_end);
        /* The others are cut at every comma, as Python's re.split did. */
        Str others = str_slice(decl, rest, decl.length);
        size_t piece = 0;
        for (size_t at = 0; at <= others.length; at++) {
            if (at < others.length && others.data[at] != ',') {
                continue;
            }
            Str name = docs_text_strip(str_slice(others, piece, at));
            if (name.length > 0) {
                *(Str *)vec_push(&names) = name;
            }
            piece = at + 1;
        }
        for (size_t i = 0; i < names.count; i++) {
            Str name = *(Str *)vec_at(&names, i);
            size_t stars = (i == 0 ? base_stars : 0) + count_char(name, '*');
            StrBuilder type;
            str_builder_init(&type, arena);
            str_builder_append(&type, base_type);
            for (size_t k = 0; k < stars; k++) {
                str_builder_append(&type, STR_LIT(" *"));
            }
            *(Declarator *)vec_push(&out) =
                (Declarator){ str_builder_result(&type),
                             element_count(without_char(arena, name, '*')) };
        }
        return out;
    }
    *(Declarator *)vec_push(&out) = (Declarator){ decl, 1 };
    return out;
}

static const DocsType *unknown_type(Arena *arena) {
    return new_type(arena, DOCS_TYPE_UNKNOWN, 0, 1, false);
}

static size_t round_up(size_t value, size_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

/* "struct { ... } name" inside a struct: the inner record gets a name of its own,
   "__anon_TAG_N" (N = fields so far), and the declaration becomes "struct __anon_TAG_N name". */
static Str name_anonymous_record(DocsTypes *types, Str tag, size_t field_count, Str declaration) {
    Str keyword = record_keyword(declaration, false);
    if (keyword.length == 0) {
        return declaration;
    }
    size_t inner_tag = docs_c_skip_spaces(declaration, keyword.length);
    size_t open = docs_c_skip_spaces(declaration, docs_c_skip_word(declaration, inner_tag));
    size_t close = last_index_of(declaration, '}', open + 1);
    if (!char_at(declaration, open, '{') || close == declaration.length) {
        return declaration;
    }
    Arena *arena = types->arena;
    Str key = str_format(arena, "__anon_%.*s_%zu", STR_PRINT(tag), field_count);
    put_record(types, key, str_equal(keyword, STR_LIT("union")),
               str_slice(declaration, open + 1, close), true);
    Str names = str_slice(declaration, docs_c_skip_spaces(declaration, close + 1),
                          declaration.length);
    return str_format(arena, "%.*s %.*s %.*s", STR_PRINT(keyword), STR_PRINT(key),
                      STR_PRINT(names.length > 0 ? names : key));
}

/* The layout of struct or union `tag`: fields in order, each at its alignment, the size
   rounded to the largest alignment. Unknown when a field's type is unknown. */
static const DocsType *record_type(DocsTypes *types, Str tag, int depth) {
    Arena *arena = types->arena;
    const Record *record = map_get(&types->records, tag);
    if (record == nullptr || depth > MAX_DEPTH) {
        return unknown_type(arena);
    }
    DocsType *type = new_type(arena, DOCS_TYPE_STRUCT, 0, 1, false);
    type->is_union = record->is_union;
    size_t offset = 0;
    Vec declarations = docs_c_split_top(arena, record->body, ';');
    for (size_t i = 0; i < declarations.count; i++) {
        Str declaration = name_anonymous_record(types, tag, type->fields.count,
                                                *(Str *)vec_at(&declarations, i));
        Vec declarators = read_declarators(arena, declaration);
        for (size_t d = 0; d < declarators.count; d++) {
            const Declarator *declarator = vec_at(&declarators, d);
            const DocsType *field = resolve(types, declarator->type, depth + 1);
            if (field->kind == DOCS_TYPE_UNKNOWN || field->kind == DOCS_TYPE_VOID
                || field->size == 0) {
                return unknown_type(arena);
            }
            size_t total = field->size * declarator->count;
            if (record->is_union) {
                *(DocsField *)vec_push(&type->fields) = (DocsField){ 0, field };
                type->size = total > type->size ? total : type->size;
            } else {
                offset = round_up(offset, field->alignment);
                for (size_t k = 0; k < declarator->count; k++) {
                    DocsField *added = vec_push(&type->fields);
                    *added = (DocsField){ offset + k * field->size, field };
                }
                offset += total;
            }
            if (field->alignment > type->alignment) {
                type->alignment = field->alignment;
            }
        }
    }
    if (!record->is_union) {
        type->size = offset;
    }
    type->size = round_up(type->size, type->alignment);
    return type;
}

static const DocsType *scalar_type(Arena *arena, const DocsScalar *scalar) {
    switch (scalar->kind) {
    case DOCS_TYPE_VOID:
        return new_type(arena, DOCS_TYPE_VOID, 0, 1, false);
    case DOCS_TYPE_FLOAT:
        return new_type(arena, DOCS_TYPE_FLOAT, scalar->size, scalar->size, true);
    case DOCS_TYPE_POINTER:
        return new_type(arena, DOCS_TYPE_POINTER, 8, 8, false);
    case DOCS_TYPE_INTEGER:
        return new_type(arena, DOCS_TYPE_INTEGER, scalar->size, scalar->size, scalar->is_signed);
    case DOCS_TYPE_UNKNOWN:
    case DOCS_TYPE_STRUCT:
        break;
    }
    return unknown_type(arena);
}

/* The words of a type, decorations dropped but a leading struct/union/enum kept, and the
   pointer stars as words of their own. */
static Vec type_words(Arena *arena, Str text) {
    Str spaced = docs_text_replace(arena, text, STR_LIT("*"), STR_LIT(" * "));
    Vec words;
    vec_init(&words, arena, sizeof(Str));
    size_t at = docs_c_skip_spaces(spaced, 0);
    while (at < spaced.length) {
        size_t end = at;
        while (end < spaced.length && docs_text_space_length(spaced, end) == 0) {
            end += 1;
        }
        Str word = str_slice(spaced, at, end);
        if (!is_decoration(word) || str_equal(word, STR_LIT("struct"))
            || str_equal(word, STR_LIT("union")) || str_equal(word, STR_LIT("enum"))) {
            *(Str *)vec_push(&words) = word;
        }
        at = docs_c_skip_spaces(spaced, end);
    }
    return words;
}

static Str join_words(Arena *arena, const Vec *words, size_t from, Str skipped) {
    StrBuilder out;
    str_builder_init(&out, arena);
    for (size_t i = from; i < words->count; i++) {
        Str word = *(Str *)vec_at(words, i);
        if (str_equal(word, skipped)) {
            continue;
        }
        if (out.length > 0) {
            str_builder_append_char(&out, ' ');
        }
        str_builder_append(&out, word);
    }
    return str_builder_result(&out);
}

static bool contains(Str text, Str part) {
    size_t ignored;
    return str_find(text, part, &ignored);
}

/* "unsigned short int", "long int", "signed": the integer forms the table lacks. */
static const DocsType *integer_spelling(DocsTypes *types, Str base) {
    Arena *arena = types->arena;
    Vec words;
    vec_init(&words, arena, sizeof(Str));
    size_t at = 0;
    while (at < base.length) {
        size_t end = at;
        while (end < base.length && base.data[end] != ' ') {
            end += 1;
        }
        *(Str *)vec_push(&words) = str_slice(base, at, end);
        at = end + 1;
    }
    Str without_int = str_equal(base, STR_LIT("int")) ? base
                                                      : join_words(arena, &words, 0,
                                                                   STR_LIT("int"));
    const DocsScalar *scalar = map_get(&types->scalars, without_int);
    if (scalar == nullptr && !str_starts_with(base, STR_LIT("unsigned"))
        && !str_starts_with(base, STR_LIT("signed"))) {
        return nullptr;
    }
    bool is_unsigned = contains(base, STR_LIT("unsigned"));
    if (scalar == nullptr) {
        scalar = map_get(&types->scalars, is_unsigned ? STR_LIT("unsigned") : STR_LIT("int"));
    }
    return new_type(arena, DOCS_TYPE_INTEGER, scalar->size, scalar->size,
                    scalar->is_signed && !is_unsigned);
}

static const DocsType *resolve_text(DocsTypes *types, Str text, int depth) {
    Arena *arena = types->arena;
    if (contains(text, STR_LIT("("))) {
        return new_type(arena, DOCS_TYPE_POINTER, 8, 8, false);
    }
    Vec words = type_words(arena, text);
    size_t first = 0;
    Str keyword = STR_LIT("");
    if (words.count > 0) {
        Str word = *(Str *)vec_at(&words, 0);
        if (str_equal(word, STR_LIT("struct")) || str_equal(word, STR_LIT("union"))
            || str_equal(word, STR_LIT("enum"))) {
            keyword = word;
            first = 1;
        }
    }
    for (size_t i = first; i < words.count; i++) {
        if (str_equal(*(Str *)vec_at(&words, i), STR_LIT("*"))) {
            return new_type(arena, DOCS_TYPE_POINTER, 8, 8, false);
        }
    }
    Str base = join_words(arena, &words, first, STR_LIT(""));
    if (str_equal(keyword, STR_LIT("enum"))) {
        return new_type(arena, DOCS_TYPE_INTEGER, 4, 4, true);
    }
    if (keyword.length > 0) {
        return record_type(types, base, depth);
    }
    const DocsScalar *scalar = map_get(&types->scalars, base);
    if (scalar != nullptr) {
        return scalar_type(arena, scalar);
    }
    const DocsType *integer = integer_spelling(types, base);
    if (integer != nullptr) {
        return integer;
    }
    const Str *alias = map_get(&types->aliases, base);
    if (alias != nullptr && depth < MAX_DEPTH) {
        return resolve(types, *alias, depth + 1);
    }
    if (map_get(&types->records, base) != nullptr) {
        return record_type(types, base, depth);
    }
    return unknown_type(arena);
}

static const DocsType *resolve(DocsTypes *types, Str text, int depth) {
    Str key = docs_c_collapse(types->arena, text);
    const DocsType *known = map_get(&types->resolved, key);
    if (known != nullptr) {
        return known;
    }
    const DocsType *type = resolve_text(types, key, depth);
    map_put(&types->resolved, key, (void *)type);
    return type;
}

const DocsType *docs_types_resolve(DocsTypes *types, Str text) {
    return resolve(types, text, 0);
}
