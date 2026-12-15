/*
 * analysis/prototypes.c — reading C declarations, in the order the Python reader did it:
 *
 *   1. comments become blank (their line breaks stay, so line numbers do not move), and
 *      preprocessor lines become empty lines, after #define NAME value is recorded;
 *   2. the text is cut into declarations at ';' and '{' (a '{' starts a body or an
 *      initializer, skipped up to its matching '}');
 *   3. each declaration has its spaces collapsed, macros expanded and attributes removed,
 *      and is read as a typedef, a function, or a variable.
 *
 * The Python reader matched declarations with regular expressions; each function below that
 * replaces one names the expression in its comment, and follows what the regular expression
 * engine did, backtracking included.
 */
#include "analysis/prototypes.h"

#include "base/file.h"
#include "base/glob.h"
#include "nasm/text.h"

/* Words that say nothing about the type of a value: storage, qualifiers, calling
   conventions and SDL's annotation macros. */
static const char *const DECORATIONS[] = {
    "extern", "static", "inline", "__inline", "__inline__", "const", "volatile", "register",
    "restrict", "__restrict", "SDLCALL", "SDL_DECLSPEC", "DECLSPEC", "__cdecl", "__stdcall",
    "__declspec", "_Noreturn", "SDL_FORCE_INLINE", "SDL_NORETURN", "SDL_MALLOC",
    "SDL_ALLOC_SIZE", "SDL_PRINTF_FORMAT_STRING", "SDL_OUT_BYTECAP", "SDL_INOUT_Z_CAP",
    "SDL_OUT_Z_CAP", "SDL_SCANF_FORMAT_STRING", "struct", "enum", "union",
};

typedef struct {
    const char *name;
    int bits;
} SizedName;

/* Integer types of a known size: <stdint.h>, SDL's own, and SDL types that are integers. */
static const SizedName FIXED_INTEGERS[] = {
    { "int8_t", 8 }, { "uint8_t", 8 }, { "int16_t", 16 }, { "uint16_t", 16 },
    { "int32_t", 32 }, { "uint32_t", 32 }, { "int64_t", 64 }, { "uint64_t", 64 },
    { "size_t", 64 }, { "ssize_t", 64 }, { "intptr_t", 64 }, { "uintptr_t", 64 },
    { "ptrdiff_t", 64 }, { "Uint8", 8 }, { "Sint8", 8 }, { "Uint16", 16 }, { "Sint16", 16 },
    { "Uint32", 32 }, { "Sint32", 32 }, { "Uint64", 64 }, { "Sint64", 64 },
    { "SDL_InitFlags", 32 }, { "SDL_AudioDeviceID", 32 }, { "SDL_PropertiesID", 32 },
    { "SDL_WindowFlags", 64 }, { "SDL_Keycode", 32 }, { "SDL_Scancode", 32 },
    { "SDL_TimerID", 32 }, { "wchar_t", 16 },
};

/* The C integer types; long is the one that differs (64 bits on Linux, 32 on Windows). */
static const SizedName INTEGERS_LP64[] = {
    { "char", 8 }, { "short", 16 }, { "int", 32 }, { "long", 64 }, { "long long", 64 },
};
static const SizedName INTEGERS_LLP64[] = {
    { "char", 8 }, { "short", 16 }, { "int", 32 }, { "long", 32 }, { "long long", 64 },
};

/* ------------------------------------------------------------------ characters and words */

/* Python's whitespace for str.split() and \s: ASCII spaces and the separators \x1c-\x1f. */
static bool is_space(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r') || (c >= 0x1c && c <= 0x1f);
}

/* \w: letters, digits, '_' and, for text that is not ASCII, every byte of a multi-byte
   character (Python counts accented letters as word characters). */
static bool is_word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
           || c == '_' || (unsigned char)c >= 0x80;
}

/* [A-Za-z_] */
static bool is_name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static size_t skip_spaces(Str text, size_t at) {
    while (at < text.length && is_space(text.data[at])) {
        at += 1;
    }
    return at;
}

static size_t skip_word(Str text, size_t at) {
    while (at < text.length && is_word(text.data[at])) {
        at += 1;
    }
    return at;
}

static Str strip(Str text) {
    size_t begin = skip_spaces(text, 0);
    size_t end = text.length;
    while (end > begin && is_space(text.data[end - 1])) {
        end -= 1;
    }
    return str_slice(text, begin, end);
}

static bool contains_char(Str text, char c) {
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] == c) {
            return true;
        }
    }
    return false;
}

/* The words of `text` (Python's text.split()). */
static Vec split_words(Arena *arena, Str text) {
    Vec words;
    vec_init(&words, arena, sizeof(Str));
    size_t at = skip_spaces(text, 0);
    while (at < text.length) {
        size_t end = at;
        while (end < text.length && !is_space(text.data[end])) {
            end += 1;
        }
        *(Str *)vec_push(&words) = str_slice(text, at, end);
        at = skip_spaces(text, end);
    }
    return words;
}

static Str join_words(Arena *arena, const Vec *words) {
    StrBuilder joined;
    str_builder_init(&joined, arena);
    for (size_t i = 0; i < words->count; i++) {
        if (i > 0) {
            str_builder_append_char(&joined, ' ');
        }
        str_builder_append(&joined, *(Str *)vec_at(words, i));
    }
    return str_builder_result(&joined);
}

/* " ".join(text.split()): one space between words, none at the ends. */
static Str collapse_spaces(Arena *arena, Str text) {
    Vec words = split_words(arena, text);
    return join_words(arena, &words);
}

/* The identifier that ends `text`: ^(.*?)([A-Za-z_]\w*)$. The lazy prefix makes it the
   longest one, so it starts at the first letter or '_' of the last run of word characters.
   On a match, `start` is where it begins. */
static bool trailing_name(Str text, size_t *start) {
    size_t at = text.length;
    while (at > 0 && is_word(text.data[at - 1])) {
        at -= 1;
    }
    while (at < text.length && !is_name_start(text.data[at])) {
        at += 1;
    }
    *start = at;
    return at < text.length;
}

static bool is_decoration(Str word) {
    for (size_t i = 0; i < sizeof(DECORATIONS) / sizeof(DECORATIONS[0]); i++) {
        if (str_equal(word, str_from_cstr(DECORATIONS[i]))) {
            return true;
        }
    }
    return false;
}

static Str *new_text(Arena *arena, Str text) {
    Str *stored = arena_alloc(arena, sizeof(Str));
    *stored = text;
    return stored;
}

/* ------------------------------------------------------------------ types */

static bool find_sized(const SizedName *table, size_t count, Str name, int *bits) {
    for (size_t i = 0; i < count; i++) {
        if (str_equal(name, str_from_cstr(table[i].name))) {
            *bits = table[i].bits;
            return true;
        }
    }
    return false;
}

static CType make_type(CTypeKind kind, int bits, Str base, int level) {
    return (CType){ .kind = kind, .bits = bits, .base = base, .level = level };
}

static CType resolve_type(const Prototypes *prototypes, Str text, int depth);

/* A base name that a typedef defines: what the typedef stands for, followed at most 8
   levels deep (a typedef of a typedef...). */
static CType resolve_typedef(const Prototypes *prototypes, Str base, const Str *meaning,
                             int depth) {
    CType type = resolve_type(prototypes, *meaning, depth + 1);
    if (type.kind == CTYPE_UNKNOWN) {
        return make_type(CTYPE_UNKNOWN, 0, base, 0);
    }
    return type;
}

static CType resolve_type(const Prototypes *prototypes, Str text, int depth) {
    Arena *arena = prototypes->arena;
    StrBuilder spaced;          /* text.replace("*", " * ") */
    str_builder_init(&spaced, arena);
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] == '*') {
            str_builder_append(&spaced, STR_LIT(" * "));
        } else {
            str_builder_append_char(&spaced, text.data[i]);
        }
    }
    Vec all_words = split_words(arena, str_builder_result(&spaced));
    Vec words;                  /* without decorations and stars */
    Vec core_words;             /* also without signed/unsigned */
    vec_init(&words, arena, sizeof(Str));
    vec_init(&core_words, arena, sizeof(Str));
    int level = 0;
    for (size_t i = 0; i < all_words.count; i++) {
        Str word = *(Str *)vec_at(&all_words, i);
        if (is_decoration(word) || str_starts_with(word, STR_LIT("SDL_IN"))
            || str_starts_with(word, STR_LIT("SDL_OUT"))) {
            continue;
        }
        if (str_equal(word, STR_LIT("*"))) {
            level += 1;
            continue;
        }
        *(Str *)vec_push(&words) = word;
        if (!str_equal(word, STR_LIT("signed")) && !str_equal(word, STR_LIT("unsigned"))) {
            *(Str *)vec_push(&core_words) = word;
        }
    }
    Str base = join_words(arena, &words);
    Str core = core_words.count > 0 ? join_words(arena, &core_words) : STR_LIT("int");
    const Str *meaning = map_get(&prototypes->typedefs, base);

    if (level > 0) {
        if (meaning != nullptr && depth < 8) {
            CType target = resolve_type(prototypes, base, depth + 1);
            if (target.kind == CTYPE_POINTER) {
                return make_type(CTYPE_POINTER, 64, target.base, target.level + level);
            }
        }
        return make_type(CTYPE_POINTER, 64, base.length > 0 ? base : STR_LIT("void"), level);
    }
    if (meaning != nullptr && depth < 8) {
        return resolve_typedef(prototypes, base, meaning, depth);
    }
    int bits;
    if (find_sized(FIXED_INTEGERS, sizeof(FIXED_INTEGERS) / sizeof(FIXED_INTEGERS[0]), base,
                   &bits)) {
        return make_type(CTYPE_INT, bits, base, 0);
    }
    if (str_equal(core, STR_LIT("bool")) || str_equal(core, STR_LIT("_Bool"))) {
        return make_type(CTYPE_BOOL, 8, STR_LIT("bool"), 0);
    }
    if (str_equal(core, STR_LIT("float"))) {
        return make_type(CTYPE_FLOAT, 32, STR_LIT("float"), 0);
    }
    if (str_equal(core, STR_LIT("double")) || str_equal(core, STR_LIT("long double"))) {
        return make_type(CTYPE_FLOAT, 64, STR_LIT("double"), 0);
    }
    if (str_equal(core, STR_LIT("void"))) {
        return make_type(CTYPE_VOID, 0, STR_LIT("void"), 0);
    }

    const SizedName *integers = prototypes->is_llp64 ? INTEGERS_LLP64 : INTEGERS_LP64;
    size_t integer_count = sizeof(INTEGERS_LP64) / sizeof(INTEGERS_LP64[0]);
    /* "long int" and "short int" name "long" and "short": the Python reader dropped every
       " int" from the words (core.replace(" int", "")), unless the type was just "int". */
    Str shortened = core;
    if (!str_equal(core, STR_LIT("int"))) {
        StrBuilder without;
        str_builder_init(&without, arena);
        size_t at = 0;
        size_t found;
        while (str_find(str_slice(core, at, core.length), STR_LIT(" int"), &found)) {
            str_builder_append(&without, str_slice(core, at, at + found));
            at += found + 4;
        }
        str_builder_append(&without, str_slice(core, at, core.length));
        shortened = str_builder_result(&without);
    }
    if (find_sized(integers, integer_count, shortened, &bits)
        || find_sized(integers, integer_count, core, &bits)) {
        return make_type(CTYPE_INT, bits, base, 0);
    }
    return make_type(CTYPE_UNKNOWN, 0, base, 0);
}

CType prototypes_type(const Prototypes *prototypes, Str text) {
    return resolve_type(prototypes, text, 0);
}

CType ctype_address(CType type) {
    return make_type(CTYPE_POINTER, 64, type.base, type.level + 1);
}

CType ctype_target(CType type) {
    if (type.level > 1) {
        return make_type(CTYPE_POINTER, 64, type.base, type.level - 1);
    }
    return make_type(CTYPE_UNKNOWN, 0, type.base, 0);
}

Str ctype_kind_name(CTypeKind kind) {
    static const char *const names[] = { "int", "float", "bool", "ptr", "void", "unknown" };
    return str_from_cstr(names[kind]);
}

Str ctype_text(Arena *arena, CType type) {
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append(&text, type.base.length > 0 ? type.base : ctype_kind_name(type.kind));
    for (int i = 0; i < type.level; i++) {
        str_builder_append_char(&text, '*');
    }
    return str_builder_result(&text);
}

/* ------------------------------------------------------------------ step 1: comments and
   preprocessor lines */

/* Python's text mode turns \r\n and a lone \r into \n when reading a file. */
static Str normalize_newlines(Arena *arena, Str text) {
    StrBuilder normal;
    str_builder_init(&normal, arena);
    for (size_t i = 0; i < text.length; i++) {
        char c = text.data[i];
        if (c == '\r') {
            str_builder_append_char(&normal, '\n');
            if (i + 1 < text.length && text.data[i + 1] == '\n') {
                i += 1;
            }
        } else {
            str_builder_append_char(&normal, c);
        }
    }
    return str_builder_result(&normal);
}

/* /\*.*?\*\/|//[^\n]* replaced by as many line breaks as the comment had. A '/' '*' that is
   never closed is not a comment. Strings are not recognized: a "//" inside one cuts it, as
   it did in the Python reader. */
static Str remove_comments(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        size_t end = at;
        size_t close;
        bool is_block = str_starts_with(str_slice(text, at, text.length), STR_LIT("/*"))
                        && str_find(str_slice(text, at + 2, text.length), STR_LIT("*/"), &close);
        if (is_block) {
            end = at + 2 + close + 2;
        } else if (str_starts_with(str_slice(text, at, text.length), STR_LIT("//"))) {
            end = at + 2;
            while (end < text.length && text.data[end] != '\n') {
                end += 1;
            }
        }
        if (end == at) {
            str_builder_append_char(&out, text.data[at]);
            at += 1;
            continue;
        }
        for (size_t i = at; i < end; i++) {
            if (text.data[i] == '\n') {
                str_builder_append_char(&out, '\n');
            }
        }
        at = end;
    }
    return str_builder_result(&out);
}

/* #\s*define\s+([A-Za-z_]\w*)(?!\()\s*(.*?)\\?$ on a stripped line. The lookahead "not
   followed by '('" makes the engine give back the name's last character when a '(' follows,
   so a function-like macro FOO(x) is recorded as a macro "FO" with the value "O(x) ...".
   Nothing uses such a name, but the Python reader did it, so this does too. */
static bool match_define(Str line, Str *name, Str *value) {
    size_t at = skip_spaces(line, 1);
    if (!str_starts_with(str_slice(line, at, line.length), STR_LIT("define"))) {
        return false;
    }
    at += 6;
    size_t name_start = skip_spaces(line, at);
    if (name_start == at || name_start >= line.length || !is_name_start(line.data[name_start])) {
        return false;
    }
    size_t name_end = skip_word(line, name_start);
    if (name_end < line.length && line.data[name_end] == '(') {
        name_end -= 1;
        if (name_end == name_start) {
            return false;
        }
    }
    *name = str_slice(line, name_start, name_end);
    Str rest = str_slice(line, skip_spaces(line, name_end), line.length);
    if (str_ends_with(rest, STR_LIT("\\"))) {
        rest = str_slice(rest, 0, rest.length - 1);
    }
    *value = strip(rest);
    return true;
}

/* Preprocessor lines (and their continuation lines) become empty; a #define is recorded the
   first time its name is seen. */
static Str remove_preprocessor(Prototypes *prototypes, Str text) {
    StrBuilder out;
    str_builder_init(&out, prototypes->arena);
    bool continues = false;
    bool first = true;
    size_t at = 0;
    Str line;
    while (nasm_next_line(text, &at, &line)) {
        if (!first) {
            str_builder_append_char(&out, '\n');
        }
        first = false;
        Str stripped = strip(line);
        if (!continues && !str_starts_with(stripped, STR_LIT("#"))) {
            str_builder_append(&out, line);
            continue;
        }
        Str name;
        Str value;
        if (!continues && match_define(stripped, &name, &value)
            && map_get(&prototypes->defines, name) == nullptr) {
            map_put(&prototypes->defines, name, new_text(prototypes->arena, value));
        }
        continues = str_ends_with(stripped, STR_LIT("\\"));
    }
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ step 2: declarations */

typedef struct {
    Str text;
    int line;                   /* of its first character that is not a space */
    bool has_body;              /* ended at '{' */
} Declaration;

/* Cuts the text at ';' and '{' at the outer level; what is inside braces is skipped. */
static Vec cut_declarations(Arena *arena, Str text) {
    Vec declarations;
    vec_init(&declarations, arena, sizeof(Declaration));
    int depth = 0;
    int line = 1;
    int start_line = 1;
    bool seen_text = false;
    size_t start = 0;
    for (size_t i = 0; i < text.length; i++) {
        char c = text.data[i];
        if (c == '\n') {
            line += 1;
        }
        if (depth > 0) {
            if (c == '{') {
                depth += 1;
            } else if (c == '}') {
                depth -= 1;
                if (depth == 0) {
                    start_line = line;
                    start = i + 1;
                }
            }
            continue;
        }
        if (c == '{' || c == ';') {
            Declaration *declaration = vec_push(&declarations);
            declaration->text = str_slice(text, start, i);
            declaration->line = start_line;
            declaration->has_body = c == '{';
            seen_text = false;
            start = i + 1;
            if (c == '{') {
                depth = 1;
            } else {
                start_line = line;
            }
            continue;
        }
        if (!seen_text) {
            start_line = line;
            seen_text = !is_space(c);
        }
    }
    return declarations;
}

/* \b([A-Za-z_]\w*)\b replaced by the macro's value, when the name is a macro whose value is
   not the name itself; repeated (at most three times) while something changes. */
static Str expand_macros(const Prototypes *prototypes, Str text) {
    for (int round = 0; round < 3; round++) {
        StrBuilder out;
        str_builder_init(&out, prototypes->arena);
        bool changed = false;
        size_t at = 0;
        while (at < text.length) {
            if (!is_word(text.data[at])) {
                str_builder_append_char(&out, text.data[at]);
                at += 1;
                continue;
            }
            size_t end = skip_word(text, at);
            Str word = str_slice(text, at, end);
            const Str *value = is_name_start(word.data[0])
                                   ? map_get(&prototypes->defines, word) : nullptr;
            if (value != nullptr && !str_equal(*value, word)) {
                str_builder_append(&out, *value);
                changed = true;
            } else {
                str_builder_append(&out, word);
            }
            at = end;
        }
        if (!changed) {
            break;
        }
        text = str_builder_result(&out);
    }
    return text;
}

/* Removes __attribute__((...)) and __declspec(...), parentheses balanced. */
static Str remove_attributes(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t at = 0;
    while (at < text.length) {
        Str rest = str_slice(text, at, text.length);
        size_t open = 0;
        int depth = 0;
        if (str_starts_with(rest, STR_LIT("__attribute__"))) {
            open = skip_spaces(rest, 13);
            depth = str_starts_with(str_slice(rest, open, rest.length), STR_LIT("((")) ? 2 : 0;
            open += 2;
        } else if (str_starts_with(rest, STR_LIT("__declspec"))) {
            open = skip_spaces(rest, 10);
            depth = open < rest.length && rest.data[open] == '(' ? 1 : 0;
            open += 1;
        }
        if (depth == 0) {
            str_builder_append_char(&out, text.data[at]);
            at += 1;
            continue;
        }
        size_t end = at + open;
        while (end < text.length && depth > 0) {
            if (text.data[end] == '(') {
                depth += 1;
            } else if (text.data[end] == ')') {
                depth -= 1;
            }
            end += 1;
        }
        at = end;
    }
    return str_builder_result(&out);
}

/* ------------------------------------------------------------------ step 3: reading one */

/* \(\s*\*\s*NAME\s*\): the name of a function pointer, "(*callback)". With `name_optional`,
   \(\s*\*\s*NAME? (no closing parenthesis needed): what a parameter's name is taken from. */
static bool find_pointer_name(Str text, bool name_optional, Str *name) {
    for (size_t open = 0; open < text.length; open++) {
        if (text.data[open] != '(') {
            continue;
        }
        size_t star = skip_spaces(text, open + 1);
        if (star >= text.length || text.data[star] != '*') {
            continue;
        }
        size_t start = skip_spaces(text, star + 1);
        size_t end = start < text.length && is_name_start(text.data[start])
                         ? skip_word(text, start) : start;
        *name = str_slice(text, start, end);
        if (name_optional) {
            return true;
        }
        size_t close = skip_spaces(text, end);
        if (end > start && close < text.length && text.data[close] == ')') {
            return true;
        }
    }
    return false;
}

static void read_typedef(Prototypes *prototypes, Str body) {
    Arena *arena = prototypes->arena;
    Str name;
    if (contains_char(body, '(')) {
        if (find_pointer_name(body, false, &name)) {
            map_put(&prototypes->typedefs, name, new_text(arena, STR_LIT("void *")));
        }
        return;
    }
    size_t start;
    if (!trailing_name(body, &start)) {
        return;
    }
    name = str_slice(body, start, body.length);
    Str type = strip(str_slice(body, 0, start));
    /* (struct|union|enum)\s+\w+, or the keyword alone: an opaque record, or an enum (int). */
    Vec words = split_words(arena, type);
    Str first = words.count > 0 ? *(Str *)vec_at(&words, 0) : (Str){ 0 };
    bool is_tag = str_equal(first, STR_LIT("struct")) || str_equal(first, STR_LIT("union"))
                  || str_equal(first, STR_LIT("enum"));
    bool is_record = false;
    if (is_tag && words.count == 1) {
        is_record = str_equal(type, first);
    } else if (is_tag && words.count == 2) {
        Str tag = *(Str *)vec_at(&words, 1);
        is_record = skip_word(tag, 0) == tag.length;
    }
    if (is_record) {
        Str meaning = str_equal(first, STR_LIT("enum")) ? STR_LIT("int") : STR_LIT("");
        map_put(&prototypes->typedefs, name, new_text(arena, meaning));
    } else {
        map_put(&prototypes->typedefs, name, new_text(arena, type));
    }
}

/* Splits a parameter list at the commas outside parentheses. */
static Vec split_parameters(Arena *arena, Str text) {
    Vec parts;
    vec_init(&parts, arena, sizeof(Str));
    int depth = 0;
    size_t start = 0;
    for (size_t at = 0; at <= text.length; at++) {
        char c = at < text.length ? text.data[at] : ',';
        if (c == '(') {
            depth += 1;
        } else if (c == ')') {
            depth -= 1;
        }
        if (c == ',' && (depth == 0 || at == text.length)) {
            Str part = strip(str_slice(text, start, at));
            if (part.length > 0) {
                *(Str *)vec_push(&parts) = part;
            }
            start = at + 1;
        }
    }
    return parts;
}

static CParameter read_parameter(Prototypes *prototypes, Str text, size_t k) {
    Arena *arena = prototypes->arena;
    Str unnamed = str_format(arena, "p%zu", k);
    if (contains_char(text, '(')) {
        Str name;
        bool found = find_pointer_name(text, true, &name);
        return (CParameter){
            .name = found && name.length > 0 ? name : unnamed,
            .type = make_type(CTYPE_POINTER, 64, STR_LIT("fn"), 1),
        };
    }

    StrBuilder without_arrays;  /* \[[^\]]*\] becomes "*": int v[4] is an int *v */
    str_builder_init(&without_arrays, arena);
    for (size_t at = 0; at < text.length; at++) {
        size_t close;
        if (text.data[at] == '['
            && str_find(str_slice(text, at, text.length), STR_LIT("]"), &close)) {
            str_builder_append_char(&without_arrays, '*');
            at += close;
        } else {
            str_builder_append_char(&without_arrays, text.data[at]);
        }
    }
    text = str_builder_result(&without_arrays);

    /* ^(.*?)([A-Za-z_]\w*)\s*$: a type, then the name. */
    Str trimmed = text;
    while (trimmed.length > 0 && is_space(trimmed.data[trimmed.length - 1])) {
        trimmed.length -= 1;
    }
    size_t start;
    if (trailing_name(trimmed, &start)) {
        Str type = strip(str_slice(text, 0, start));
        Str name = str_slice(trimmed, start, trimmed.length);
        if (type.length > 0 && !is_decoration(name) && !str_equal(type, STR_LIT("unsigned"))
            && !str_equal(type, STR_LIT("signed"))) {
            return (CParameter){ name, resolve_type(prototypes, str_slice(text, 0, start), 0) };
        }
    }
    return (CParameter){ unnamed, resolve_type(prototypes, text, 0) };
}

/* ^(?P<ret>.*?[\s*])(?P<name>[A-Za-z_]\w*)\s*\((?P<params>.*)\)\s*$: the result type ends
   at the first space or '*' that is followed by a name and '('; the parameters run to the
   last ')'. */
static bool match_function(Str text, Str *result, Str *name, Str *parameters) {
    size_t last = text.length;
    while (last > 0 && is_space(text.data[last - 1])) {
        last -= 1;
    }
    if (last == 0 || text.data[last - 1] != ')') {
        return false;
    }
    size_t close = last - 1;
    for (size_t at = 1; at < text.length; at++) {
        char before = text.data[at - 1];
        if (!(is_space(before) || before == '*') || !is_name_start(text.data[at])) {
            continue;
        }
        size_t name_end = skip_word(text, at);
        size_t open = skip_spaces(text, name_end);
        if (open < text.length && text.data[open] == '(' && open < close) {
            *result = str_slice(text, 0, at);
            *name = str_slice(text, at, name_end);
            *parameters = str_slice(text, open + 1, close);
            return true;
        }
    }
    return false;
}

static void read_function(Prototypes *prototypes, Map *functions, const Declaration *declaration,
                          Str result, Str name, Str parameter_text, Str file, bool has_sysv) {
    Arena *arena = prototypes->arena;
    CFunction *function = arena_alloc(arena, sizeof(CFunction));
    vec_init(&function->parameters, arena, sizeof(CParameter));
    parameter_text = strip(parameter_text);
    if (parameter_text.length > 0 && !str_equal(parameter_text, STR_LIT("void"))) {
        Vec parts = split_parameters(arena, parameter_text);
        for (size_t k = 0; k < parts.count; k++) {
            Str part = *(Str *)vec_at(&parts, k);
            if (str_equal(part, STR_LIT("..."))) {
                function->is_variadic = true;
                continue;
            }
            *(CParameter *)vec_push(&function->parameters) = read_parameter(prototypes, part, k);
        }
    }
    function->name = name;
    function->result = resolve_type(prototypes, result, 0);
    function->is_defined = declaration->has_body;
    function->file = file;
    function->line = declaration->line;
    function->has_sysv_attribute = has_sysv;

    const CFunction *old = map_get(functions, name);
    if (old == nullptr || (declaration->has_body && !old->is_defined)) {
        map_put(functions, name, function);
    }
}

/* ^(.*?)([A-Za-z_]\w*)\s*(\[[^\]]*\])?\s*(=.*)?$ with something before the name: a variable,
   maybe an array, maybe initialized. */
static bool match_variable(Str text, Str *name) {
    for (size_t at = 0; at < text.length; at++) {
        if (!is_name_start(text.data[at])) {
            continue;
        }
        size_t end = skip_word(text, at);
        size_t next = skip_spaces(text, end);
        size_t close;
        if (next < text.length && text.data[next] == '['
            && str_find(str_slice(text, next, text.length), STR_LIT("]"), &close)) {
            next = skip_spaces(text, next + close + 1);
        }
        if (next == text.length || text.data[next] == '=') {
            *name = str_slice(text, at, end);
            return strip(str_slice(text, 0, at)).length > 0;
        }
    }
    return false;
}

static void read_declaration(Prototypes *prototypes, Map *functions, Map *variables,
                             const Declaration *declaration, Str file) {
    Arena *arena = prototypes->arena;
    Str text = collapse_spaces(arena, declaration->text);
    if (text.length == 0) {
        return;
    }
    text = expand_macros(prototypes, text);
    size_t found;
    bool has_sysv = str_find(text, STR_LIT("sysv_abi"), &found);
    text = collapse_spaces(arena, remove_attributes(arena, text));

    if (str_starts_with(text, STR_LIT("typedef"))) {
        read_typedef(prototypes, strip(str_slice(text, 7, text.length)));
        return;
    }
    bool is_record = str_starts_with(text, STR_LIT("struct"))
                     || str_starts_with(text, STR_LIT("union"))
                     || str_starts_with(text, STR_LIT("enum"));
    if (is_record && !contains_char(text, '(')) {
        return;
    }
    Str result;
    Str name;
    Str parameters;
    if (match_function(text, &result, &name, &parameters) && !contains_char(result, '=')) {
        read_function(prototypes, functions, declaration, result, name, parameters, file,
                      has_sysv);
        return;
    }
    if (match_variable(text, &name) && map_get(variables, name) == nullptr) {
        map_put(variables, name, new_text(arena, file));
    }
}

/* Reads `text` with the macros and typedefs of `prototypes`, putting functions and variables
   in the maps given (headers are read into maps of their own first). */
static void read_text(Prototypes *prototypes, Map *functions, Map *variables, Str text,
                      Str file) {
    Arena *arena = prototypes->arena;
    text = remove_comments(arena, normalize_newlines(arena, text));
    text = remove_preprocessor(prototypes, text);
    Vec declarations = cut_declarations(arena, text);
    for (size_t i = 0; i < declarations.count; i++) {
        read_declaration(prototypes, functions, variables, vec_at(&declarations, i), file);
    }
}

/* ------------------------------------------------------------------ public */

void prototypes_init(Prototypes *prototypes, Arena *arena, bool is_llp64) {
    prototypes->arena = arena;
    prototypes->is_llp64 = is_llp64;
    map_init(&prototypes->functions, arena);
    map_init(&prototypes->typedefs, arena);
    map_init(&prototypes->defines, arena);
    map_init(&prototypes->variables, arena);
}

void prototypes_read(Prototypes *prototypes, Str text, Str file) {
    read_text(prototypes, &prototypes->functions, &prototypes->variables, text, file);
}

const CFunction *prototypes_function(const Prototypes *prototypes, Str name) {
    return map_get(&prototypes->functions, name);
}

/* \b(NAME1|NAME2|...)\s*\(: whether the header calls or declares one of the names. A name
   is a whole word, so it is enough to look at the words. */
static bool mentions_any(Str text, const Map *names) {
    size_t at = 0;
    while (at < text.length) {
        if (!is_word(text.data[at])) {
            at += 1;
            continue;
        }
        size_t end = skip_word(text, at);
        size_t open = skip_spaces(text, end);
        if (open < text.length && text.data[open] == '('
            && map_get(names, str_slice(text, at, end)) != nullptr) {
            return true;
        }
        at = end;
    }
    return false;
}

/* Takes `name` out of `names` (Str), if it is there. */
static void remove_name(Vec *names, Str name) {
    Str *items = names->items;
    for (size_t i = 0; i < names->count; i++) {
        if (str_equal(items[i], name)) {
            items[i] = items[names->count - 1];
            names->count -= 1;
            return;
        }
    }
}

void prototypes_load(Prototypes *prototypes, const Vec *sources, const Vec *include_dirs,
                     const Vec *wanted) {
    Arena *arena = prototypes->arena;
    Error error;
    for (size_t i = 0; i < sources->count; i++) {
        Str path = *(Str *)vec_at(sources, i);
        Str text;
        if (file_read_all(arena, path, &text, &error)) {
            prototypes_read(prototypes, text, path);
        }
    }

    /* The names still missing. `searched` keeps the first list: the Python reader built its
       search pattern once, and stopped a folder at the first header that left nothing
       missing, but in each folder after that it still read the first header mentioning a
       searched name (for its typedefs, macros and variables). This does the same. */
    Vec missing;
    Map searched;
    vec_init(&missing, arena, sizeof(Str));
    map_init(&searched, arena);
    for (size_t i = 0; i < wanted->count; i++) {
        Str name = *(Str *)vec_at(wanted, i);
        if (prototypes_function(prototypes, name) == nullptr
            && map_get(&searched, name) == nullptr) {
            *(Str *)vec_push(&missing) = name;
            map_put(&searched, name, vec_at(wanted, i));
        }
    }
    if (missing.count == 0) {
        return;
    }
    for (size_t d = 0; d < include_dirs->count; d++) {
        Vec headers = glob_files(arena, *(Str *)vec_at(include_dirs, d), STR_LIT("**/*.h"));
        glob_sort_paths(&headers);
        for (size_t h = 0; h < headers.count; h++) {
            Str path = *(Str *)vec_at(&headers, h);
            Str text;
            if (!file_read_all(arena, path, &text, &error) || !mentions_any(text, &searched)) {
                continue;
            }
            Map functions;
            Map variables;
            map_init(&functions, arena);
            map_init(&variables, arena);
            read_text(prototypes, &functions, &variables, text, path);
            for (size_t i = 0; i < functions.entries.count; i++) {
                const MapEntry *entry = vec_at(&functions.entries, i);
                size_t before = missing.count;
                remove_name(&missing, entry->key);
                if (missing.count < before) {
                    map_put(&prototypes->functions, entry->key, entry->value);
                }
            }
            for (size_t i = 0; i < variables.entries.count; i++) {
                const MapEntry *entry = vec_at(&variables.entries, i);
                if (map_get(&prototypes->variables, entry->key) == nullptr) {
                    map_put(&prototypes->variables, entry->key, entry->value);
                }
            }
            if (missing.count == 0) {
                break;
            }
        }
    }
}
