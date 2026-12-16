/*
 * server/complete.c — completion and the signature tip. See complete.h.
 *
 * The order of the candidates is the Python version's (complete.py): how well the label
 * matches what was typed, then the kind, the length and the label ignoring case.
 */
#include "server/complete.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/glob.h"

/* The NASM 3.02 reserved words (appendix F of its manual), one a line; the instructions and
   directives offered at the start of a line come from it. TODO(C8): the same list lives in
   asmdbg/docs for the Python version until it is retired. */
static const char NASM_RESERVED[] = {
#embed "nasm_reserved.txt"
};

static const char *const SIZE_WORDS[] = { "byte",  "word",  "dword", "qword", "tword",
                                          "oword", "yword", "zword", "rel",   "abs" };

static const char *const DIRECTIVES[] = {
    "section", "segment", "global",   "extern", "common", "bits",     "default",
    "org",     "align",   "alignb",   "times",  "db",     "dw",       "dd",
    "dq",      "dt",      "do",       "dy",     "dz",     "resb",     "resw",
    "resd",    "resq",    "rest",     "reso",   "resy",   "resz",     "equ",
    "incbin",  "struc",   "endstruc", "istruc", "iend",   "at",       "absolute",
    "cpu",     "float",   "static",   "required", "sectalign", "warning",
};

static const char *const PREPROCESSOR[] = {
    "%define", "%xdefine", "%idefine", "%undef",  "%assign", "%macro",   "%endmacro",
    "%imacro", "%include", "%if",      "%ifdef",  "%ifndef", "%elif",    "%else",
    "%endif",  "%rep",     "%endrep",  "%error",  "%warning", "%push",   "%pop",
    "%local",  "%strlen",  "%substr",  "%line",
};

static const char *const C_KEYWORDS[] = {
    "auto",     "break",     "case",      "char",      "const",          "continue",
    "default",  "do",        "double",    "else",      "enum",           "extern",
    "float",    "for",       "goto",      "if",        "inline",         "int",
    "long",     "register",  "restrict",  "return",    "short",          "signed",
    "sizeof",   "static",    "struct",    "switch",    "typedef",        "union",
    "unsigned", "void",      "volatile",  "while",     "bool",           "true",
    "false",    "_Alignas",  "_Alignof",  "_Atomic",   "_Bool",          "_Generic",
    "_Noreturn", "_Static_assert", "_Thread_local", "#include", "#define", "#ifdef",
    "#ifndef",  "#endif",    "#if",       "#else",     "#elif",          "#pragma",
};

static const char *const SYSV_INTEGER[] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9" };
static const char *const WIN64_INTEGER[] = { "rcx", "rdx", "r8", "r9" };

constexpr size_t COMPLETION_LIMIT = 80;

/* ------------------------------------------------------------------ word lists */

static bool contains_cstr(const char *const *list, size_t count, Str word) {
    for (size_t i = 0; i < count; i++) {
        if (str_equal(word, str_from_cstr(list[i]))) {
            return true;
        }
    }
    return false;
}

/* rax..rsp, eax..esp, ax..spl, r8..r15 with d/w/b, xmm0..15, ymm0..15, rip. */
static Vec register_names(Arena *arena) {
    static const char *const BASE[] = { "ax", "bx", "cx", "dx", "si", "di", "bp", "sp" };
    static const char *const SMALL[] = { "ax",  "bx",  "cx",  "dx",  "si",  "di",  "bp",
                                         "sp",  "al",  "bl",  "cl",  "dl",  "ah",  "bh",
                                         "ch",  "dh",  "sil", "dil", "bpl", "spl" };
    Vec names;
    vec_init(&names, arena, sizeof(Str));
    for (size_t i = 0; i < 8; i++) {
        *(Str *)vec_push(&names) = str_format(arena, "r%s", BASE[i]);
    }
    for (size_t i = 0; i < 8; i++) {
        *(Str *)vec_push(&names) = str_format(arena, "e%s", BASE[i]);
    }
    for (size_t i = 0; i < sizeof SMALL / sizeof SMALL[0]; i++) {
        *(Str *)vec_push(&names) = str_from_cstr(SMALL[i]);
    }
    static const char *const SUFFIXES[] = { "", "d", "w", "b" };
    for (int n = 8; n < 16; n++) {
        for (size_t s = 0; s < 4; s++) {
            *(Str *)vec_push(&names) = str_format(arena, "r%d%s", n, SUFFIXES[s]);
        }
    }
    for (int n = 0; n < 16; n++) {
        *(Str *)vec_push(&names) = str_format(arena, "xmm%d", n);
    }
    for (int n = 0; n < 16; n++) {
        *(Str *)vec_push(&names) = str_format(arena, "ymm%d", n);
    }
    *(Str *)vec_push(&names) = STR_LIT("rip");
    return names;
}

static bool is_digits(Str text) {
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] < '0' || text.data[i] > '9') {
            return false;
        }
    }
    return text.length > 0;
}

/* r\d+[dwb]?|[xyz]mm\d+|k\d|st\d|cr\d+|dr\d+|tr\d|[c-gs]s|a(16|32|64)|o(16|32|64) */
static bool is_register_like(Str w) {
    if (w.length >= 2 && w.data[0] == 'r') {
        Str digits = str_slice(w, 1, w.length);
        if (digits.length > 1 && strchr("dwb", digits.data[digits.length - 1]) != nullptr) {
            digits.length -= 1;
        }
        if (is_digits(digits)) {
            return true;
        }
    }
    if (w.length >= 4 && strchr("xyz", w.data[0]) != nullptr && w.data[1] == 'm'
        && w.data[2] == 'm' && is_digits(str_slice(w, 3, w.length))) {
        return true;
    }
    bool one_digit = w.length >= 2 && is_digits(str_slice(w, w.length - 1, w.length));
    if ((w.length == 2 && w.data[0] == 'k' && one_digit)
        || (w.length == 3 && ((w.data[0] == 's' && w.data[1] == 't')
                              || (w.data[0] == 't' && w.data[1] == 'r')) && one_digit)) {
        return true;
    }
    if (w.length >= 3 && ((w.data[0] == 'c' && w.data[1] == 'r')
                          || (w.data[0] == 'd' && w.data[1] == 'r'))
        && is_digits(str_slice(w, 2, w.length))) {
        return true;
    }
    if (w.length == 2 && w.data[1] == 's'
        && ((w.data[0] >= 'c' && w.data[0] <= 'g') || w.data[0] == 's')) {
        return true;
    }
    if (w.length == 3 && (w.data[0] == 'a' || w.data[0] == 'o')) {
        Str bits = str_slice(w, 1, 3);
        return str_equal(bits, STR_LIT("16")) || str_equal(bits, STR_LIT("32"))
               || str_equal(bits, STR_LIT("64"));
    }
    return false;
}

static bool is_mnemonic_shape(Str w) {
    if (w.length == 0 || w.data[0] < 'a' || w.data[0] > 'z') {
        return false;
    }
    for (size_t i = 1; i < w.length; i++) {
        char c = w.data[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
            return false;
        }
    }
    return true;
}

static int compare_strs(const void *a, const void *b) {
    Str x = *(const Str *)a;
    Str y = *(const Str *)b;
    int order = memcmp(x.data, y.data, x.length < y.length ? x.length : y.length);
    return order != 0 ? order : (x.length > y.length) - (x.length < y.length);
}

/* The instructions of the reserved word list: lower-case words that are not registers,
   sizes, directives or prefixes; sorted, each once. */
static Vec instruction_words(Arena *arena, const Vec *registers) {
    Vec words;
    vec_init(&words, arena, sizeof(Str));
    Str list = { NASM_RESERVED, sizeof NASM_RESERVED };
    size_t start = 0;
    while (start < list.length) {
        size_t end = start;
        while (end < list.length && list.data[end] != '\n') {
            end += 1;
        }
        Str word = str_trim(str_slice(list, start, end));
        start = end + 1;
        bool is_register = false;
        for (size_t r = 0; r < registers->count && !is_register; r++) {
            is_register = str_equal(*(Str *)vec_at(registers, r), word);
        }
        if (word.length == 0 || word.data[0] == '#' || !is_mnemonic_shape(word) || is_register
            || contains_cstr(SIZE_WORDS, sizeof SIZE_WORDS / sizeof SIZE_WORDS[0], word)
            || contains_cstr(DIRECTIVES, sizeof DIRECTIVES / sizeof DIRECTIVES[0], word)
            || is_register_like(word)) {
            continue;
        }
        *(Str *)vec_push(&words) = word;
    }
    qsort(words.items, words.count, sizeof(Str), compare_strs);
    Vec unique;
    vec_init(&unique, arena, sizeof(Str));
    for (size_t i = 0; i < words.count; i++) {
        Str word = *(Str *)vec_at(&words, i);
        if (unique.count == 0 || !str_equal(*(Str *)vec_at(&unique, unique.count - 1), word)) {
            *(Str *)vec_push(&unique) = word;
        }
    }
    return unique;
}

/* ------------------------------------------------------------------ the library catalog */

static bool is_identifier(Str text) {
    if (text.length == 0 || !((text.data[0] >= 'A' && text.data[0] <= 'Z')
                              || (text.data[0] >= 'a' && text.data[0] <= 'z')
                              || text.data[0] == '_')) {
        return false;
    }
    for (size_t i = 1; i < text.length; i++) {
        if (!str_is_word_char(text.data[i])) {
            return false;
        }
    }
    return true;
}

/* The text with every run of white space made one space, and none at the ends. */
static Str collapse_spaces(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t i = 0;
    while (i < text.length) {
        while (i < text.length && str_is_space(text.data[i])) {
            i += 1;
        }
        size_t start = i;
        while (i < text.length && !str_is_space(text.data[i])) {
            i += 1;
        }
        if (i > start) {
            if (str_builder_result(&out).length > 0) {
                str_builder_append_char(&out, ' ');
            }
            str_builder_append(&out, str_slice(text, start, i));
        }
    }
    return str_builder_result(&out);
}

/* Whether `name` appears in `text` as \bNAME\s*\( (a call or declaration). */
static bool mentions_call(Str text, Str name) {
    for (size_t at = 0; at + name.length <= text.length; at++) {
        if (memcmp(text.data + at, name.data, name.length) != 0 || !str_is_word_boundary(text, at)) {
            continue;
        }
        size_t next = at + name.length;
        while (next < text.length && str_is_space(text.data[next])) {
            next += 1;
        }
        if (next < text.length && text.data[next] == '(') {
            return true;
        }
    }
    return false;
}

static void add_library_entry(LibraryCatalog *catalog, Arena *arena, Str library,
                              LibraryEntry entry) {
    Vec *list = map_get(&catalog->by_library, library);
    if (list == nullptr) {
        list = arena_alloc(arena, sizeof *list);
        vec_init(list, arena, sizeof(LibraryEntry));
        map_put(&catalog->by_library, library, list);
    }
    *(LibraryEntry *)vec_push(list) = entry;
}

static Str value_text(const Value *row, size_t index) {
    const Value *item = row->items.count > index ? value_array_at(row, index) : nullptr;
    return item != nullptr && item->kind == VALUE_STRING ? item->string : (Str){ 0 };
}

void complete_catalog_init(LibraryCatalog *catalog, Arena *arena, const Value *rows) {
    map_init(&catalog->by_library, arena);
    map_init(&catalog->signatures, arena);
    for (size_t r = 0; rows != nullptr && r < rows->items.count; r++) {
        const Value *row = value_array_at(rows, r);
        Str library = value_text(row, 0);
        Str title = value_text(row, 1);
        Str kind = value_text(row, 2);
        Str signature = value_text(row, 3);
        Vec names;
        vec_init(&names, arena, sizeof(Str));
        if (str_equal(library, STR_LIT("c"))) {
            /* cppreference titles list several names: "strtol, strtoll". */
            size_t start = 0;
            for (size_t i = 0; i <= title.length; i++) {
                if (i == title.length || title.data[i] == ',') {
                    *(Str *)vec_push(&names) = str_trim(str_slice(title, start, i));
                    start = i + 1;
                }
            }
        } else {
            size_t end = 0;
            while (end < title.length && !str_is_space(title.data[end])) {
                end += 1;
            }
            *(Str *)vec_push(&names) = str_slice(title, 0, end);
        }
        char *one_line = arena_alloc(arena, signature.length + 1);
        for (size_t i = 0; i < signature.length; i++) {
            one_line[i] = signature.data[i] == '\n' ? ' ' : signature.data[i];
        }
        for (size_t n = 0; n < names.count; n++) {
            Str name = *(Str *)vec_at(&names, n);
            if (!is_identifier(name)) {
                continue;
            }
            add_library_entry(catalog, arena, library,
                              (LibraryEntry){ name, kind, { one_line, signature.length } });
            if (str_equal(kind, STR_LIT("function")) && signature.length > 0
                && mentions_call(signature, name) && map_get(&catalog->signatures, name) == nullptr) {
                LibrarySignature *known = arena_alloc(arena, sizeof *known);
                *known = (LibrarySignature){ collapse_spaces(arena, signature), library };
                map_put(&catalog->signatures, name, known);
            }
        }
    }
}

/* (?<![A-Za-z0-9])NAMEW?\b: the Win32 name, with or without its W. */
static bool mentions_win32(Str text, Str name) {
    if (str_ends_with(name, STR_LIT("W"))) {
        name.length -= 1;
    }
    for (size_t at = 0; name.length > 0 && at + name.length <= text.length; at++) {
        if (memcmp(text.data + at, name.data, name.length) != 0) {
            continue;
        }
        char before = at > 0 ? text.data[at - 1] : ' ';
        if ((before >= 'A' && before <= 'Z') || (before >= 'a' && before <= 'z')
            || (before >= '0' && before <= '9')) {
            continue;
        }
        size_t end = at + name.length;
        if (end < text.length && text.data[end] == 'W' && str_is_word_boundary(text, end + 1)) {
            return true;
        }
        if (str_is_word_boundary(text, end)) {
            return true;
        }
    }
    return false;
}

Vec complete_libraries_for(const LibraryCatalog *catalog, Arena *arena, Str text) {
    Vec libraries;
    vec_init(&libraries, arena, sizeof(Str));
    *(Str *)vec_push(&libraries) = STR_LIT("c");
    size_t at;
    if (str_find(text, STR_LIT("SDL"), &at)) {
        *(Str *)vec_push(&libraries) = STR_LIT("sdl3");
    }
    static const char *const PREFIXES[][2] = { { "TTF_", "sdl3_ttf" },
                                               { "MIX_", "sdl3_mixer" },
                                               { "IMG_", "sdl3_image" } };
    for (size_t i = 0; i < 3; i++) {
        if (str_find(text, str_from_cstr(PREFIXES[i][0]), &at)) {
            *(Str *)vec_push(&libraries) = str_from_cstr(PREFIXES[i][1]);
        }
    }
    const Vec *win32 = map_get(&catalog->by_library, STR_LIT("win32"));
    bool uses_win32 = str_find(str_lower(arena, text), STR_LIT("user32"), &at);
    for (size_t i = 0; win32 != nullptr && i < win32->count && !uses_win32; i++) {
        const LibraryEntry *entry = vec_at(win32, i);
        uses_win32 = str_equal(entry->kind, STR_LIT("function")) && mentions_win32(text, entry->name);
    }
    if (uses_win32) {
        *(Str *)vec_push(&libraries) = STR_LIT("win32");
    }
    return libraries;
}

/* ------------------------------------------------------------------ candidates */

typedef struct {
    Str label;
    Str kind;
    Str detail;
    int rank;
    /* For sorting: the kind's rank, the label in lower case, the order added. */
    int kind_rank;
    Str lower;
    size_t order;
} Item;

typedef struct {
    Arena *arena;
    Vec items;                  /* Item */
    Map seen;                   /* label -> (any) */
} Items;

static void add_item(Items *items, Str label, Str kind, Str detail) {
    if (map_get(&items->seen, label) != nullptr) {
        return;
    }
    map_put(&items->seen, label, items);
    *(Item *)vec_push(&items->items) = (Item){ .label = label, .kind = kind, .detail = detail };
}

static void add_words(Items *items, const char *const *words, size_t count, const char *kind) {
    for (size_t i = 0; i < count; i++) {
        add_item(items, str_from_cstr(words[i]), str_from_cstr(kind), (Str){ 0 });
    }
}

/* "main.asm:12" of a definition. */
static Str place_of(Arena *arena, const NavDefinition *definition) {
    return str_format(arena, "%.*s:%d", STR_PRINT(file_name_of(definition->file)),
                      definition->line);
}

static bool is_kind(const NavDefinition *definition, const char *kind) {
    return str_equal(definition->kind, str_from_cstr(kind));
}

/* 0: starts the same (case too), 1: starts the same ignoring case, 2: contains it; -1: no. */
static int match_rank(Arena *arena, Str label, Str prefix) {
    if (prefix.length == 0) {
        return 1;
    }
    if (str_starts_with(label, prefix)) {
        return 0;
    }
    Str lower_label = str_lower(arena, label);
    Str lower_prefix = str_lower(arena, prefix);
    if (str_starts_with(lower_label, lower_prefix)) {
        return 1;
    }
    size_t at;
    if (prefix.length >= 3 && str_find(lower_label, lower_prefix, &at)) {
        return 2;
    }
    return -1;
}

static int kind_rank(Str kind) {
    static const struct {
        const char *kind;
        int rank;
    } RANKS[] = { { "local", 0 },  { "label", 1 },    { "function", 1 },    { "data", 1 },
                  { "field", 0 },  { "equ", 2 },      { "define", 2 },      { "macro", 2 },
                  { "struc", 3 },  { "extern", 2 },   { "register", 2 },    { "instruction", 1 },
                  { "directive", 3 }, { "keyword", 3 }, { "lib", 4 },        { "type", 3 } };
    for (size_t i = 0; i < sizeof RANKS / sizeof RANKS[0]; i++) {
        if (str_equal(kind, str_from_cstr(RANKS[i].kind))) {
            return RANKS[i].rank;
        }
    }
    return 5;
}

/* Python's sort key: (match rank, kind rank, length, lower-case label); the order added
   breaks the remaining ties, as Python's stable sort keeps them. */
static int compare_items(const void *a, const void *b) {
    const Item *x = a;
    const Item *y = b;
    if (x->rank != y->rank) {
        return x->rank < y->rank ? -1 : 1;
    }
    if (x->kind_rank != y->kind_rank) {
        return x->kind_rank < y->kind_rank ? -1 : 1;
    }
    if (x->label.length != y->label.length) {
        return x->label.length < y->label.length ? -1 : 1;
    }
    int order = compare_strs(&x->lower, &y->lower);
    if (order != 0) {
        return order;
    }
    return (x->order > y->order) - (x->order < y->order);
}

/* The characters of a name before the cursor: [\w.$@?%#]*$ */
static Str typed_prefix(Str before) {
    size_t start = before.length;
    while (start > 0) {
        char c = before.data[start - 1];
        if (!str_is_word_char(c) && strchr(".$@?%#", c) == nullptr) {
            break;
        }
        start -= 1;
    }
    return str_slice(before, start, before.length);
}

/* The byte where character `column` starts. */
static size_t byte_offset(Str text, int column) {
    size_t at = 0;
    for (int seen = 0; at < text.length; at++) {
        if (((unsigned char)text.data[at] & 0xC0) != 0x80) {
            if (seen == column) {
                return at;
            }
            seen += 1;
        }
    }
    return at;
}

static bool is_jump(Arena *arena, Str word) {
    Str w = str_lower(arena, word);
    if (str_equal(w, STR_LIT("call")) || str_equal(w, STR_LIT("jmp"))) {
        return true;
    }
    if (str_starts_with(w, STR_LIT("loop"))) {
        for (size_t i = 4; i < w.length; i++) {
            if (!str_is_word_char(w.data[i])) {
                return false;
            }
        }
        return true;
    }
    if (w.length < 2 || w.length > 5 || w.data[0] != 'j') {
        return false;
    }
    for (size_t i = 1; i < w.length; i++) {
        if (w.data[i] < 'a' || w.data[i] > 'z') {
            return false;
        }
    }
    return true;
}

static void add_library_names(Items *items, const LibraryCatalog *catalog, const Vec *libraries,
                              bool only_functions, bool kind_as_detail) {
    for (size_t l = 0; l < libraries->count; l++) {
        Str library = *(Str *)vec_at(libraries, l);
        const Vec *list = map_get(&catalog->by_library, library);
        for (size_t i = 0; list != nullptr && i < list->count; i++) {
            const LibraryEntry *entry = vec_at(list, i);
            if (only_functions && !str_equal(entry->kind, STR_LIT("function"))) {
                continue;
            }
            Str detail = entry->signature;
            if (detail.length == 0 && kind_as_detail) {
                detail = str_format(items->arena, "%.*s %.*s", STR_PRINT(library),
                                    STR_PRINT(entry->kind));
            }
            add_item(items, entry->name, STR_LIT("lib"), detail);
        }
    }
}

static void add_c_candidates(Items *items, const NavIndex *index, const LibraryCatalog *catalog,
                             const Vec *libraries) {
    add_words(items, C_KEYWORDS, sizeof C_KEYWORDS / sizeof C_KEYWORDS[0], "keyword");
    for (size_t i = 0; i < index->definitions.entries.count; i++) {
        const MapEntry *entry = vec_at(&index->definitions.entries, i);
        const NavDefinition *first = vec_at(entry->value, 0);
        if (navigate_is_c_file(first->file)) {
            add_item(items, entry->key, first->kind, place_of(items->arena, first));
        }
    }
    add_library_names(items, catalog, libraries, false, true);
}

/* Starts with `enclosing` + '.': a local label of the current function. */
static bool is_local_of(Str name, Str enclosing) {
    return enclosing.length > 0 && name.length > enclosing.length
           && str_starts_with(name, enclosing) && name.data[enclosing.length] == '.';
}

static const char *add_asm_candidates(Items *items, const NavIndex *index,
                                      const LibraryCatalog *catalog, const Vec *libraries,
                                      Str file, int line, Str head, Str prefix) {
    Arena *arena = items->arena;
    size_t semicolon;
    Str code = str_find(head, STR_LIT(";"), &semicolon) ? str_slice(head, 0, semicolon) : head;
    Vec words;                  /* Str: the tokens of the line, without commas */
    vec_init(&words, arena, sizeof(Str));
    for (size_t i = 0; i < code.length;) {
        while (i < code.length && (str_is_space(code.data[i]) || code.data[i] == ',')) {
            i += 1;
        }
        size_t start = i;
        while (i < code.length && !str_is_space(code.data[i]) && code.data[i] != ',') {
            i += 1;
        }
        if (i > start) {
            *(Str *)vec_push(&words) = str_slice(code, start, i);
        }
    }
    Str trimmed = code;
    while (trimmed.length > 0 && str_is_space(trimmed.data[trimmed.length - 1])) {
        trimmed.length -= 1;
    }
    size_t first = 0;
    if (str_ends_with(trimmed, STR_LIT(":")) && words.count == 1) {
        first = 1;
    } else if (words.count > 0 && str_ends_with(*(Str *)vec_at(&words, 0), STR_LIT(":"))) {
        first = 1;
    }
    size_t word_count = words.count - first;
    Str first_word = word_count > 0 ? *(Str *)vec_at(&words, first) : (Str){ 0 };
    int brackets = 0;
    for (size_t i = 0; i < code.length; i++) {
        brackets += code.data[i] == '[' ? 1 : code.data[i] == ']' ? -1 : 0;
    }
    bool in_memory = brackets > 0;

    Str struc_head = { 0 };
    size_t last_dot = prefix.length;
    while (last_dot > 0 && prefix.data[last_dot - 1] != '.') {
        last_dot -= 1;
    }
    if (last_dot > 0 && !str_starts_with(prefix, STR_LIT("."))) {
        struc_head = str_slice(prefix, 0, last_dot - 1);
    }
    bool is_struc = false;
    const Vec *heads = struc_head.length > 0 ? map_get(&index->definitions, struc_head) : nullptr;
    for (size_t i = 0; heads != nullptr && i < heads->count && !is_struc; i++) {
        is_struc = is_kind(vec_at(heads, i), "struc");
    }
    const Vec *definitions = &index->definitions.entries;
    if (is_struc) {
        Str start = str_format(arena, "%.*s.", STR_PRINT(struc_head));
        for (size_t i = 0; i < definitions->count; i++) {
            const MapEntry *entry = vec_at(definitions, i);
            const NavDefinition *definition = vec_at(entry->value, 0);
            if (str_starts_with(entry->key, start) && is_kind(definition, "field")) {
                add_item(items, entry->key, STR_LIT("field"), place_of(arena, definition));
            }
        }
        return "field";
    }
    if (word_count == 0) {
        Vec registers = register_names(arena);
        Vec instructions = instruction_words(arena, &registers);
        for (size_t i = 0; i < instructions.count; i++) {
            add_item(items, *(Str *)vec_at(&instructions, i), STR_LIT("instruction"), (Str){ 0 });
        }
        Vec directives;
        vec_init(&directives, arena, sizeof(Str));
        for (size_t i = 0; i < sizeof DIRECTIVES / sizeof DIRECTIVES[0]; i++) {
            *(Str *)vec_push(&directives) = str_from_cstr(DIRECTIVES[i]);
        }
        qsort(directives.items, directives.count, sizeof(Str), compare_strs);
        for (size_t i = 0; i < directives.count; i++) {
            add_item(items, *(Str *)vec_at(&directives, i), STR_LIT("directive"), (Str){ 0 });
        }
        add_words(items, PREPROCESSOR, sizeof PREPROCESSOR / sizeof PREPROCESSOR[0], "directive");
        for (size_t i = 0; i < definitions->count; i++) {
            const MapEntry *entry = vec_at(definitions, i);
            const NavDefinition *definition = vec_at(entry->value, 0);
            if (is_kind(definition, "macro")) {
                add_item(items, entry->key, STR_LIT("macro"), place_of(arena, definition));
            }
        }
        return "start";
    }
    Str enclosing = navigate_enclosing_label(index, file, line);
    if (word_count == 1 && is_jump(arena, first_word)) {
        for (size_t i = 0; i < definitions->count; i++) {
            const MapEntry *entry = vec_at(definitions, i);
            const NavDefinition *definition = vec_at(entry->value, 0);
            if (is_kind(definition, "local") && is_local_of(entry->key, enclosing)) {
                add_item(items, str_slice(entry->key, enclosing.length, entry->key.length),
                         STR_LIT("local"), place_of(arena, definition));
            } else if (is_kind(definition, "label") || is_kind(definition, "function")) {
                add_item(items, entry->key, definition->kind, place_of(arena, definition));
            }
        }
        for (size_t i = 0; i < index->externs.entries.count; i++) {
            const MapEntry *entry = vec_at(&index->externs.entries, i);
            const LibrarySignature *known = map_get(&catalog->signatures, entry->key);
            add_item(items, entry->key, STR_LIT("extern"),
                     known != nullptr ? known->signature : STR_LIT("extern"));
        }
        if (str_equal(str_lower(arena, first_word), STR_LIT("call"))) {
            add_library_names(items, catalog, libraries, true, false);
        }
        return "target";
    }
    Vec registers = register_names(arena);
    for (size_t i = 0; i < registers.count; i++) {
        add_item(items, *(Str *)vec_at(&registers, i), STR_LIT("register"), (Str){ 0 });
    }
    if (!in_memory) {
        add_words(items, SIZE_WORDS, sizeof SIZE_WORDS / sizeof SIZE_WORDS[0], "keyword");
    }
    static const char *const OPERAND_KINDS[] = { "data",  "equ",   "define", "field",
                                                 "struc", "label", "common", "macro" };
    for (size_t i = 0; i < definitions->count; i++) {
        const MapEntry *entry = vec_at(definitions, i);
        const NavDefinition *definition = vec_at(entry->value, 0);
        if (is_kind(definition, "local")) {
            if (is_local_of(entry->key, enclosing)) {
                add_item(items, str_slice(entry->key, enclosing.length, entry->key.length),
                         STR_LIT("local"), place_of(arena, definition));
            }
            continue;
        }
        if (contains_cstr(OPERAND_KINDS, sizeof OPERAND_KINDS / sizeof OPERAND_KINDS[0],
                          definition->kind)) {
            add_item(items, entry->key, definition->kind, place_of(arena, definition));
        }
    }
    for (size_t i = 0; i < index->externs.entries.count; i++) {
        add_item(items, ((MapEntry *)vec_at(&index->externs.entries, i))->key, STR_LIT("extern"),
                 (Str){ 0 });
    }
    return in_memory ? "memory" : "operand";
}

Value *complete_items(const NavIndex *index, const LibraryCatalog *catalog,
                      const Vec *libraries, Arena *arena, Str file, int line, Str text,
                      int column) {
    Str before = str_slice(text, 0, byte_offset(text, column));
    Str prefix = typed_prefix(before);
    Str head = str_slice(before, 0, before.length - prefix.length);
    Items items = { .arena = arena };
    vec_init(&items.items, arena, sizeof(Item));
    map_init(&items.seen, arena);
    const char *context = "c";
    if (navigate_is_c_file(file)) {
        add_c_candidates(&items, index, catalog, libraries);
    } else {
        context = add_asm_candidates(&items, index, catalog, libraries, file, line, head, prefix);
    }

    Vec matched;                /* Item */
    vec_init(&matched, arena, sizeof(Item));
    for (size_t i = 0; i < items.items.count; i++) {
        Item item = *(Item *)vec_at(&items.items, i);
        item.rank = match_rank(arena, item.label, prefix);
        if (item.rank < 0) {
            continue;
        }
        item.kind_rank = kind_rank(item.kind);
        item.lower = str_lower(arena, item.label);
        item.order = i;
        *(Item *)vec_push(&matched) = item;
    }
    qsort(matched.items, matched.count, sizeof(Item), compare_items);
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < matched.count && i < COMPLETION_LIMIT; i++) {
        const Item *item = vec_at(&matched, i);
        Value *object = value_new_object(arena);
        value_object_set(object, STR_LIT("label"), value_new_string(arena, item->label));
        value_object_set(object, STR_LIT("insert"), value_new_string(arena, item->label));
        value_object_set(object, STR_LIT("kind"), value_new_string(arena, item->kind));
        value_object_set(object, STR_LIT("detail"), value_new_string(arena, item->detail));
        value_array_push(list, object);
    }
    Value *result = value_new_object(arena);
    value_object_set(result, STR_LIT("prefix"), value_new_string(arena, prefix));
    value_object_set(result, STR_LIT("context"), value_new_string(arena, str_from_cstr(context)));
    value_object_set(result, STR_LIT("items"), list);
    value_object_set(result, STR_LIT("total"), value_new_integer(arena, (int64_t)matched.count));
    return result;
}

/* ------------------------------------------------------------------ signature */

static Str abi_for(const Project *project, Str name) {
    if (str_ends_with(name, STR_LIT("_sysv"))) {
        return STR_LIT("sysv");
    }
    if (project == nullptr) {
        return STR_LIT("sysv");
    }
    for (size_t i = 0; i < project->abi_rules.count; i++) {
        const ProjectAbiRule *rule = vec_at(&project->abi_rules, i);
        if (glob_match(rule->pattern, name, false)) {
            return str_from_cstr(rule->abi->name);
        }
    }
    return str_from_cstr(project->default_abi->name);
}

/* [^;{]*\bNAME\s*\([^)]*\) in `text`: from the start of the piece that holds the name (after
   the last ';' or '{') to the ')' that closes its parameters. */
static bool find_declaration(Str text, Str name, Str *found) {
    size_t start = 0;
    while (start <= text.length) {
        size_t end = start;
        while (end < text.length && text.data[end] != ';' && text.data[end] != '{') {
            end += 1;
        }
        for (size_t at = end; at-- > start;) {
            if (at + name.length > text.length || memcmp(text.data + at, name.data, name.length) != 0
                || !str_is_word_boundary(text, at)) {
                continue;
            }
            size_t open = at + name.length;
            while (open < text.length && str_is_space(text.data[open])) {
                open += 1;
            }
            if (open == text.length || text.data[open] != '(') {
                continue;
            }
            size_t close = open + 1;
            while (close < text.length && text.data[close] != ')') {
                close += 1;
            }
            if (close < text.length) {
                *found = str_slice(text, start, close + 1);
                return true;
            }
        }
        start = end + 1;
    }
    return false;
}

typedef struct {
    Str head;
    Vec parameters;             /* Str */
    bool is_variadic;
} SignatureParts;

/* \(([^()]*(?:\([^()]*\)[^()]*)*)\)\s*;?\s*$ : the parameter list at the end, one level of
   parentheses allowed inside. */
static bool find_parameter_list(Str signature, size_t *open, size_t *close) {
    size_t end = signature.length;
    while (end > 0 && str_is_space(signature.data[end - 1])) {
        end -= 1;
    }
    if (end > 0 && signature.data[end - 1] == ';') {
        end -= 1;
        while (end > 0 && str_is_space(signature.data[end - 1])) {
            end -= 1;
        }
    }
    if (end == 0 || signature.data[end - 1] != ')') {
        return false;
    }
    *close = end - 1;
    for (size_t start = 0; start < *close; start++) {
        if (signature.data[start] != '(') {
            continue;
        }
        int depth = 0;
        bool is_valid = true;
        for (size_t i = start + 1; i < *close && is_valid; i++) {
            depth += signature.data[i] == '(' ? 1 : signature.data[i] == ')' ? -1 : 0;
            is_valid = depth == 0 || depth == 1;
        }
        if (is_valid && depth == 0) {
            *open = start;
            return true;
        }
    }
    return false;
}

static SignatureParts split_signature(Arena *arena, Str signature) {
    SignatureParts parts = { .head = signature };
    vec_init(&parts.parameters, arena, sizeof(Str));
    size_t open;
    size_t close;
    if (!find_parameter_list(signature, &open, &close)) {
        return parts;
    }
    parts.head = str_trim(str_slice(signature, 0, open));
    Str inner = str_trim(str_slice(signature, open + 1, close));
    int depth = 0;
    size_t start = 0;
    for (size_t i = 0; i <= inner.length; i++) {
        char c = i < inner.length ? inner.data[i] : ',';
        if (c == ',' && depth == 0) {
            Str part = str_trim(str_slice(inner, start, i));
            if (i < inner.length || part.length > 0) {
                *(Str *)vec_push(&parts.parameters) = part;
            }
            start = i + 1;
            continue;
        }
        depth += (c == '(' || c == '[') - (c == ')' || c == ']');
    }
    Str *items = parts.parameters.items;
    if (parts.parameters.count > 0 && str_equal(items[parts.parameters.count - 1], STR_LIT("..."))) {
        parts.is_variadic = true;
        parts.parameters.count -= 1;
    }
    if (parts.parameters.count == 1 && str_equal(items[0], STR_LIT("void"))) {
        parts.parameters.count = 0;
    }
    return parts;
}

/* A float or double passed by value (not a pointer to one). */
static bool is_float_parameter(Str parameter) {
    Str type = parameter;
    size_t end = parameter.length;
    size_t name_start = end;
    while (name_start > 0 && str_is_word_char(parameter.data[name_start - 1])) {
        name_start -= 1;
    }
    size_t spaces = name_start;
    while (spaces > 0 && str_is_space(parameter.data[spaces - 1])) {
        spaces -= 1;
    }
    /* [\w*]\s+\w+$ : a type, white space, then the parameter's name. */
    if (name_start < end && spaces < name_start && spaces > 0
        && (str_is_word_char(parameter.data[spaces - 1]) || parameter.data[spaces - 1] == '*')) {
        type = str_slice(parameter, 0, name_start);
    }
    size_t at;
    if (str_find(type, STR_LIT("*"), &at)) {
        return false;
    }
    static const char *const FLOATS[] = { "float", "double" };
    for (size_t f = 0; f < 2; f++) {
        Str word = str_from_cstr(FLOATS[f]);
        for (size_t i = 0; i + word.length <= type.length; i++) {
            if (memcmp(type.data + i, word.data, word.length) == 0 && str_is_word_boundary(type, i)
                && str_is_word_boundary(type, i + word.length)) {
                return true;
            }
        }
    }
    return false;
}

static Value *argument_locations(Arena *arena, const Vec *parameters, Str abi) {
    Value *registers = value_new_array(arena);
    bool is_win64 = str_equal(abi, STR_LIT("win64"));
    int integers = 0;
    int floats = 0;
    int stack = 0;
    for (size_t i = 0; i < parameters->count; i++) {
        bool is_float = is_float_parameter(*(Str *)vec_at(parameters, i));
        Str where;
        if (is_win64) {
            where = i < 4 ? (is_float ? str_format(arena, "xmm%zu", i)
                                      : str_from_cstr(WIN64_INTEGER[i]))
                          : str_format(arena, "[rsp+%zu]", 32 + 8 * (i - 4));
        } else if (is_float && floats < 8) {
            where = str_format(arena, "xmm%d", floats++);
        } else if (!is_float && integers < 6) {
            where = str_from_cstr(SYSV_INTEGER[integers++]);
        } else {
            where = str_format(arena, "[rsp+%d]", 8 * stack++);
        }
        value_array_push(registers, value_new_string(arena, where));
    }
    return registers;
}

/* The declaration of `name` in the project's C (its definition line and the next three). */
static bool project_declaration(const NavIndex *index, Arena *arena, Str name, Str *signature,
                                Str *source) {
    const Vec *list = map_get(&index->definitions, name);
    for (size_t i = 0; list != nullptr && i < list->count; i++) {
        const NavDefinition *definition = vec_at(list, i);
        if (!is_kind(definition, "function")) {
            continue;
        }
        Vec lines = navigate_lines(arena, definition->file);
        StrBuilder text;
        str_builder_init(&text, arena);
        for (int n = definition->line - 1; n < definition->line + 3; n++) {
            if (n >= 0 && (size_t)n < lines.count) {
                if (str_builder_result(&text).length > 0 || n > definition->line - 1) {
                    str_builder_append_char(&text, ' ');
                }
                str_builder_append(&text, *(Str *)vec_at(&lines, n));
            }
        }
        Str found;
        if (find_declaration(str_builder_result(&text), name, &found)) {
            *signature = collapse_spaces(arena, found);
            *source = place_of(arena, definition);
            return true;
        }
    }
    return false;
}

Value *complete_signature(const NavIndex *index, const LibraryCatalog *catalog,
                          const Project *project, Arena *arena, Str name, Str file) {
    Str signature = { 0 };
    Str source = { 0 };
    Str base = str_ends_with(name, STR_LIT("_sysv")) ? str_slice(name, 0, name.length - 5) : name;
    Str candidates[2] = { name, base };
    for (size_t c = 0; c < 2 && signature.length == 0; c++) {
        if (project_declaration(index, arena, candidates[c], &signature, &source)) {
            break;
        }
        const LibrarySignature *known = map_get(&catalog->signatures, candidates[c]);
        if (known != nullptr) {
            signature = known->signature;
            source = known->library;
        }
    }
    Value *result = value_new_object(arena);
    if (signature.length == 0) {
        return result;
    }
    SignatureParts parts = split_signature(arena, signature);
    Str abi = abi_for(project, name);
    value_object_set(result, STR_LIT("name"), value_new_string(arena, name));
    value_object_set(result, STR_LIT("signature"), value_new_string(arena, signature));
    Value *parameters = value_new_array(arena);
    for (size_t i = 0; i < parts.parameters.count; i++) {
        value_array_push(parameters, value_new_string(arena, *(Str *)vec_at(&parts.parameters, i)));
    }
    value_object_set(result, STR_LIT("params"), parameters);
    value_object_set(result, STR_LIT("variadic"), value_new_bool(arena, parts.is_variadic));
    value_object_set(result, STR_LIT("source"), value_new_string(arena, source));
    value_object_set(result, STR_LIT("abi"), value_new_string(arena, abi));
    if (!navigate_is_c_file(file)) {
        value_object_set(result, STR_LIT("registers"),
                         argument_locations(arena, &parts.parameters, abi));
        Value *notes = value_new_array(arena);
        if (str_equal(abi, STR_LIT("win64"))) {
            value_array_push(notes, value_new_string(arena, STR_LIT(
                "Win64: 32 bytes de shadow space antes do call; argumentos 5+ acima dele")));
            if (parts.is_variadic) {
                value_array_push(notes, value_new_string(arena, STR_LIT(
                    "variadica: float/double tambem no registrador inteiro correspondente")));
            }
        } else if (parts.is_variadic) {
            value_array_push(notes, value_new_string(arena, STR_LIT(
                "variadica: al = numero de registradores xmm usados")));
        }
        value_object_set(result, STR_LIT("notes"), notes);
    }
    return result;
}
