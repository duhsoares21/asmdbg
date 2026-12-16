/*
 * server/navigate.c — go to definition and find usages. See navigate.h.
 *
 * The Python version (navigate.py) reads C with regular expressions; here each expression
 * is a small function that does what the expression matched, named after it, so the two
 * find the same definitions.
 */
#include "server/navigate.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"

/* ------------------------------------------------------------------ text */

static bool is_identifier_start(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

/* \w plus the characters NASM allows in names, the ones a usage must not touch. */
static bool is_name_char(char c) {
    return str_is_word_char(c) || c == '$' || c == '@' || c == '?';
}

static bool ends_with_lower(Arena *arena, Str path, const char *const *suffixes) {
    Str lower = str_lower(arena, path);
    for (size_t i = 0; suffixes[i] != nullptr; i++) {
        if (str_ends_with(lower, str_from_cstr(suffixes[i]))) {
            return true;
        }
    }
    return false;
}

bool navigate_is_c_file(Str path) {
    Str tail = path.length > 2 ? str_slice(path, path.length - 2, path.length) : path;
    return tail.length == 2 && tail.data[0] == '.'
           && (tail.data[1] == 'c' || tail.data[1] == 'C' || tail.data[1] == 'h'
               || tail.data[1] == 'H');
}

static bool is_asm_file(Arena *arena, Str path) {
    static const char *const ASM[] = { ".asm", ".nasm", ".inc", ".mac", ".s", nullptr };
    return ends_with_lower(arena, path, ASM);
}

/* How many characters the first `bytes` bytes of UTF-8 text hold. */
static int character_count(Str text, size_t bytes) {
    int count = 0;
    for (size_t i = 0; i < bytes && i < text.length; i++) {
        count += ((unsigned char)text.data[i] & 0xC0) != 0x80;
    }
    return count;
}

Vec navigate_lines(Arena *arena, Str path) {
    Vec lines;
    vec_init(&lines, arena, sizeof(Str));
    Str text;
    Error error;
    if (!file_read_all(arena, path, &text, &error)) {
        return lines;
    }
    size_t start = 0;
    while (start < text.length) {
        size_t end = start;
        while (end < text.length && text.data[end] != '\n' && text.data[end] != '\r') {
            end += 1;
        }
        *(Str *)vec_push(&lines) = str_slice(text, start, end);
        start = end + 1;
        if (end < text.length && text.data[end] == '\r' && start < text.length
            && text.data[start] == '\n') {
            start += 1;
        }
    }
    return lines;
}

static Str line_of(Arena *arena, Str path, int number) {
    Vec lines = navigate_lines(arena, path);
    return number > 0 && (size_t)number <= lines.count ? *(Str *)vec_at(&lines, number - 1)
                                                        : (Str){ 0 };
}

/* The first `word` in `text` that no name character touches: on the left also not '.' (and
   '#' with `no_hash`), on the right not a name character. -1 when there is none. */
static long find_word(Str text, Str word, bool no_hash, bool ignore_case) {
    for (size_t at = 0; word.length > 0 && at + word.length <= text.length; at++) {
        bool is_same = ignore_case ? strncasecmp(text.data + at, word.data, word.length) == 0
                                   : memcmp(text.data + at, word.data, word.length) == 0;
        if (!is_same) {
            continue;
        }
        char before = at > 0 ? text.data[at - 1] : ' ';
        size_t after = at + word.length;
        if ((at > 0 && (is_name_char(before) || before == '.' || (no_hash && before == '#')))
            || (after < text.length && is_name_char(text.data[after]))) {
            continue;
        }
        return (long)at;
    }
    return -1;
}

/* The text before a comment (';' in asm, '//' in C), not cutting inside a string. */
static Str strip_comment(Str text, bool is_asm) {
    char quote = 0;
    for (size_t i = 0; i < text.length; i++) {
        char c = text.data[i];
        if (quote != 0) {
            quote = c == quote ? 0 : quote;
        } else if (c == '"' || c == '\'' || c == '`') {
            quote = c;
        } else if (is_asm && c == ';') {
            return str_slice(text, 0, i);
        } else if (!is_asm && c == '/' && i + 1 < text.length && text.data[i + 1] == '/') {
            return str_slice(text, 0, i);
        }
    }
    return text;
}

/* Python's str.strip(): the white space of str_is_space at both ends. */
static Str strip(Str text) {
    size_t begin = 0;
    size_t end = text.length;
    while (begin < end && str_is_space(text.data[begin])) {
        begin += 1;
    }
    while (end > begin && str_is_space(text.data[end - 1])) {
        end -= 1;
    }
    return str_slice(text, begin, end);
}

static Str path_key(Arena *arena, Str path) {
    Str full = str_lower(arena, file_full_path(arena, path));
    char *copy = (char *)full.data;
    for (size_t i = 0; i < full.length; i++) {
        copy[i] = copy[i] == '/' ? '\\' : copy[i];
    }
    return full;
}

/* ------------------------------------------------------------------ building the index */

static void add_definition(NavIndex *index, NavDefinition definition) {
    Vec *list = map_get(&index->definitions, definition.name);
    if (list == nullptr) {
        list = arena_alloc(index->arena, sizeof *list);
        vec_init(list, index->arena, sizeof(NavDefinition));
        map_put(&index->definitions, definition.name, list);
    }
    for (size_t i = 0; i < list->count; i++) {
        const NavDefinition *known = vec_at(list, i);
        if (str_equal(known->file, definition.file) && known->line == definition.line
            && str_equal(known->kind, definition.kind)) {
            return;
        }
    }
    *(NavDefinition *)vec_push(list) = definition;
}

static void add_file(NavIndex *index, Str path) {
    Str full = file_full_path(index->arena, path);
    for (size_t i = 0; i < index->files.count; i++) {
        if (file_same_path(*(Str *)vec_at(&index->files, i), full)) {
            return;
        }
    }
    FileStamp stamp;
    if (file_stamp(full, &stamp)) {
        *(Str *)vec_push(&index->files) = full;
        *(FileStamp *)vec_push(&index->stamps) = stamp;
    }
}

static NavDefinition definition_at(NavIndex *index, Str name, const char *kind,
                                   NasmPosition site, const char *scope) {
    return (NavDefinition){ .name = name, .kind = str_from_cstr(kind),
                            .file = file_full_path(index->arena, site.file), .line = site.line,
                            .scope = str_from_cstr(scope) };
}

static const char *visibility_name(NasmVisibility visibility) {
    return visibility == NASM_VISIBILITY_GLOBAL   ? "global"
           : visibility == NASM_VISIBILITY_EXTERN ? "extern"
                                                  : "local";
}

static void add_label(NavIndex *index, Str file, int line, Str name) {
    Str key = path_key(index->arena, file);
    Vec *list = map_get(&index->labels, key);
    if (list == nullptr) {
        list = arena_alloc(index->arena, sizeof *list);
        vec_init(list, index->arena, sizeof(NavLabel));
        map_put(&index->labels, key, list);
    }
    *(NavLabel *)vec_push(list) = (NavLabel){ line, name };
}

static bool is_definition_directive(Str name) {
    static const char *const NAMES[] = { "define", "xdefine", "idefine", "ixdefine", "assign",
                                         "iassign", "defstr", "deftok" };
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        if (str_equal(name, str_from_cstr(NAMES[i]))) {
            return true;
        }
    }
    return false;
}

static void add_table(NavIndex *index, const NasmSymbolTable *table, const Map *field_names) {
    Arena *arena = index->arena;
    const NasmDirectiveScan *scan = &table->preprocessed->scan;
    for (size_t i = 0; i < scan->files.count; i++) {
        add_file(index, *(Str *)vec_at(&scan->files, i));
    }
    for (size_t i = 0; i < table->symbols.entries.count; i++) {
        const NasmSymbol *symbol = ((MapEntry *)vec_at(&table->symbols.entries, i))->value;
        if (symbol->is_special || map_get(field_names, symbol->name) != nullptr
            || symbol->kind == NASM_SYMBOL_EXTERN) {
            continue;
        }
        const char *kind = symbol->is_local                     ? "local"
                           : symbol->kind == NASM_SYMBOL_EQU    ? "equ"
                           : nasm_symbol_is_data(symbol)        ? "data"
                           : symbol->kind == NASM_SYMBOL_COMMON ? "common"
                                                                : "label";
        NavDefinition definition = definition_at(index, symbol->name, kind, symbol->site,
                                                 visibility_name(symbol->visibility));
        add_definition(index, definition);
        if (symbol->kind == NASM_SYMBOL_LABEL && !symbol->is_local) {
            add_label(index, definition.file, definition.line, symbol->name);
        }
    }
    for (size_t i = 0; i < table->externs.entries.count; i++) {
        const MapEntry *entry = vec_at(&table->externs.entries, i);
        Vec *list = map_get(&index->externs, entry->key);
        if (list == nullptr) {
            list = arena_alloc(arena, sizeof *list);
            vec_init(list, arena, sizeof(NavDefinition));
            map_put(&index->externs, entry->key, list);
        }
        *(NavDefinition *)vec_push(list)
            = definition_at(index, entry->key, "extern", *(NasmPosition *)entry->value, "extern");
    }
    for (size_t i = 0; i < table->strucs.entries.count; i++) {
        const NasmStruc *struc = ((MapEntry *)vec_at(&table->strucs.entries, i))->value;
        add_definition(index, definition_at(index, struc->name, "struc", struc->site, ""));
        for (size_t f = 0; f < struc->fields.count; f++) {
            const NasmField *field = vec_at(&struc->fields, f);
            Str name = str_format(arena, "%.*s.%.*s", STR_PRINT(struc->name),
                                  STR_PRINT(field->name));
            add_definition(index, definition_at(index, name, "field", field->site, ""));
        }
    }
    for (size_t i = 0; i < scan->directives.count; i++) {
        const NasmDirective *directive = vec_at(&scan->directives, i);
        Str args = strip(directive->args);
        if (!is_definition_directive(directive->name) || args.length == 0) {
            continue;
        }
        size_t end = 0;
        while (end < args.length && !str_is_space(args.data[end]) && args.data[end] != '(') {
            end += 1;
        }
        Str name = str_slice(args, 0, end);
        add_definition(index, definition_at(index, name, "define", directive->position, ""));
        if (directive->name.data[0] == 'i') {
            Str *original = arena_alloc(arena, sizeof *original);
            *original = name;
            map_put(&index->ignore_case_names, str_lower(arena, name), original);
        }
    }
    for (size_t i = 0; i < scan->macros.count; i++) {
        const NasmMacro *macro = vec_at(&scan->macros, i);
        add_definition(index, definition_at(index, macro->name, "macro", macro->position, ""));
    }
}

static int compare_labels(const void *a, const void *b) {
    const NavLabel *x = a;
    const NavLabel *y = b;
    if (x->line != y->line) {
        return x->line < y->line ? -1 : 1;
    }
    int order = memcmp(x->name.data, y->name.data,
                       x->name.length < y->name.length ? x->name.length : y->name.length);
    return order != 0 ? order : (x->name.length > y->name.length) - (x->name.length < y->name.length);
}

static bool is_skipped_header_folder(Str name) {
    static const char *const SKIPPED[] = { ".git", ".idea", "external", "build", "out", ".venv",
                                           "__pycache__", ".asmdbg" };
    for (size_t i = 0; i < sizeof SKIPPED / sizeof SKIPPED[0]; i++) {
        if (str_equal(name, str_from_cstr(SKIPPED[i]))) {
            return true;
        }
    }
    return str_starts_with(name, STR_LIT("cmake-build"));
}

/* The project's own headers, in os.walk's order: a folder's files, then its subfolders. */
static void add_headers(NavIndex *index, Str folder) {
    Vec entries = file_list_folder(index->arena, folder);
    for (size_t i = 0; i < entries.count; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        if (!entry->is_folder && str_ends_with(str_lower(index->arena, entry->name), STR_LIT(".h"))) {
            add_file(index, file_join(index->arena, folder, entry->name));
        }
    }
    for (size_t i = 0; i < entries.count; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        if (entry->is_folder && !is_skipped_header_folder(entry->name)) {
            add_headers(index, file_join(index->arena, folder, entry->name));
        }
    }
}

/* ------------------------------------------------------------------ C definitions */

static size_t skip_spaces(Str text, size_t at) {
    while (at < text.length && str_is_space(text.data[at])) {
        at += 1;
    }
    return at;
}

static size_t identifier_end(Str text, size_t at) {
    while (at < text.length && str_is_word_char(text.data[at])) {
        at += 1;
    }
    return at;
}

static bool starts_word(Str text, size_t at, const char *word) {
    Str w = str_from_cstr(word);
    return at + w.length <= text.length && memcmp(text.data + at, w.data, w.length) == 0
           && str_is_word_boundary(text, at + w.length);
}

/* ^\s*#\s*define\s+([A-Za-z_]\w*) */
static bool match_define(Str code, Str *name) {
    size_t at = skip_spaces(code, 0);
    if (at == code.length || code.data[at] != '#') {
        return false;
    }
    at = skip_spaces(code, at + 1);
    if (!str_starts_with(str_slice(code, at, code.length), STR_LIT("define"))) {
        return false;
    }
    size_t name_at = skip_spaces(code, at + 6);
    if (name_at == at + 6 || name_at == code.length || !is_identifier_start(code.data[name_at])) {
        return false;
    }
    *name = str_slice(code, name_at, identifier_end(code, name_at));
    return true;
}

/* The function line: no keyword at its start, then [\w\s*]+ up to a name and '(' with no ';'
   after it. The name is the identifier just before the first '(', never the first
   character of the line. */
static bool match_function(Str code, size_t *name_at, size_t *name_end) {
    static const char *const KEYWORDS[] = { "return", "if", "while", "for", "switch", "else",
                                            "case", "do" };
    if (code.length == 0 || !is_identifier_start(code.data[0])) {
        return false;
    }
    for (size_t i = 0; i < sizeof KEYWORDS / sizeof KEYWORDS[0]; i++) {
        if (starts_word(code, 0, KEYWORDS[i])) {
            return false;
        }
    }
    size_t open;
    if (!str_find(code, STR_LIT("("), &open)
        || str_find(str_slice(code, open, code.length), STR_LIT(";"), &(size_t){ 0 })) {
        return false;
    }
    for (size_t i = 0; i < open; i++) {
        char c = code.data[i];
        if (!str_is_word_char(c) && !str_is_space(c) && c != '*') {
            return false;
        }
    }
    size_t end = open;
    while (end > 0 && str_is_space(code.data[end - 1])) {
        end -= 1;
    }
    size_t start = end;
    while (start > 0 && str_is_word_char(code.data[start - 1])) {
        start -= 1;
    }
    if (start == end || start == 0 || !is_identifier_start(code.data[start])) {
        return false;
    }
    *name_at = start;
    *name_end = end;
    return true;
}

/* \s*\([^;]*\)\s*(?:__attribute__\s*\(\(.*?\)\)\s*)?\{ at the start of `rest`. */
static bool opens_body(Str rest) {
    size_t open = skip_spaces(rest, 0);
    if (open == rest.length || rest.data[open] != '(') {
        return false;
    }
    for (size_t close = open + 1; close < rest.length && rest.data[close] != ';'; close++) {
        if (rest.data[close] != ')') {
            continue;
        }
        size_t at = skip_spaces(rest, close + 1);
        if (at < rest.length && rest.data[at] == '{') {
            return true;
        }
        if (!str_starts_with(str_slice(rest, at, rest.length), STR_LIT("__attribute__"))) {
            continue;
        }
        at = skip_spaces(rest, at + 13);
        if (!str_starts_with(str_slice(rest, at, rest.length), STR_LIT("(("))) {
            continue;
        }
        for (size_t end = at + 2; end + 1 < rest.length; end++) {
            if (rest.data[end] == ')' && rest.data[end + 1] == ')') {
                size_t brace = skip_spaces(rest, end + 2);
                if (brace < rest.length && rest.data[brace] == '{') {
                    return true;
                }
            }
        }
    }
    return false;
}

/* ^\s*(?:typedef\s+)?(?:struct|union|enum)\s+([A-Za-z_]\w*)\s*(?:\{|$) */
static bool match_tagged(Str code, Str *name) {
    size_t at = skip_spaces(code, 0);
    if (str_starts_with(str_slice(code, at, code.length), STR_LIT("typedef"))) {
        size_t after = skip_spaces(code, at + 7);
        if (after > at + 7) {
            at = after;
        }
    }
    static const char *const TAGS[] = { "struct", "union", "enum" };
    for (size_t i = 0; i < sizeof TAGS / sizeof TAGS[0]; i++) {
        Str tag = str_from_cstr(TAGS[i]);
        if (!str_starts_with(str_slice(code, at, code.length), tag)) {
            continue;
        }
        size_t name_at = skip_spaces(code, at + tag.length);
        if (name_at == at + tag.length || name_at == code.length
            || !is_identifier_start(code.data[name_at])) {
            return false;
        }
        size_t end = identifier_end(code, name_at);
        size_t next = skip_spaces(code, end);
        if (next == code.length || code.data[next] == '{') {
            *name = str_slice(code, name_at, end);
            return true;
        }
        return false;
    }
    return false;
}

/* ^\s*\}\s*([A-Za-z_]\w*)\s*; */
static bool match_closing(Str code, Str *name) {
    size_t at = skip_spaces(code, 0);
    if (at == code.length || code.data[at] != '}') {
        return false;
    }
    size_t name_at = skip_spaces(code, at + 1);
    if (name_at == code.length || !is_identifier_start(code.data[name_at])) {
        return false;
    }
    size_t end = identifier_end(code, name_at);
    size_t next = skip_spaces(code, end);
    if (next == code.length || code.data[next] != ';') {
        return false;
    }
    *name = str_slice(code, name_at, end);
    return true;
}

/* ^\s*typedef\b[^;{]*?\b([A-Za-z_]\w*)\s*; : the name just before the first ';', with no
   '{' before it. */
static bool match_simple_typedef(Str code, Str *name) {
    size_t at = skip_spaces(code, 0);
    if (!starts_word(code, at, "typedef")) {
        return false;
    }
    size_t stop = at + 7;
    while (stop < code.length && code.data[stop] != ';' && code.data[stop] != '{') {
        stop += 1;
    }
    if (stop == code.length || code.data[stop] == '{') {
        return false;
    }
    size_t end = stop;
    while (end > at + 7 && str_is_space(code.data[end - 1])) {
        end -= 1;
    }
    size_t start = end;
    while (start > at + 7 && str_is_word_char(code.data[start - 1])) {
        start -= 1;
    }
    if (start == end || !is_identifier_start(code.data[start])
        || !str_is_word_boundary(code, start)) {
        return false;
    }
    *name = str_slice(code, start, end);
    return true;
}

static void add_c_definition(NavIndex *index, Str name, const char *kind, Str file, int line,
                             Str code, const char *scope) {
    size_t found = 0;
    long column = str_find(code, name, &found) ? (long)found : -1;
    add_definition(index, (NavDefinition){
                              .name = str_copy(index->arena, name), .kind = str_from_cstr(kind),
                              .file = file, .line = line,
                              .column = column < 0 ? -1 : character_count(code, (size_t)column),
                              .scope = str_from_cstr(scope) });
}

static int count_char(Str text, char c) {
    int count = 0;
    for (size_t i = 0; i < text.length; i++) {
        count += text.data[i] == c;
    }
    return count;
}

static void read_c_file(NavIndex *index, Str file) {
    Arena *arena = index->arena;
    Vec lines = navigate_lines(arena, file);
    int depth = 0;
    for (size_t n = 0; n < lines.count; n++) {
        Str raw = *(Str *)vec_at(&lines, n);
        size_t comment;
        Str code = str_find(raw, STR_LIT("//"), &comment) ? str_slice(raw, 0, comment) : raw;
        int line = (int)n + 1;
        Str name;
        size_t name_at;
        size_t name_end;
        if (match_define(code, &name)) {
            add_c_definition(index, name, "define", file, line, code, "");
        } else if (depth == 0 && match_function(code, &name_at, &name_end)) {
            /* A definition when this line or one of the next three opens the body. */
            StrBuilder rest;
            str_builder_init(&rest, arena);
            str_builder_append(&rest, str_slice(code, name_end, code.length));
            str_builder_append_char(&rest, '\n');
            for (size_t k = n + 1; k < lines.count && k < n + 4; k++) {
                if (k > n + 1) {
                    str_builder_append_char(&rest, '\n');
                }
                str_builder_append(&rest, *(Str *)vec_at(&lines, k));
            }
            if (opens_body(str_builder_result(&rest))) {
                add_c_definition(index, str_slice(code, name_at, name_end), "function", file,
                                 line, code, "global");
            }
        }
        if (depth <= 0 && match_tagged(code, &name)) {
            add_c_definition(index, name, "type", file, line, code, "");
        }
        if (depth <= 1 && match_closing(code, &name)) {
            add_c_definition(index, name, "type", file, line, code, "");
        }
        if (depth <= 0 && match_simple_typedef(code, &name)) {
            add_c_definition(index, name, "type", file, line, code, "");
        }
        depth += count_char(code, '{') - count_char(code, '}');
        depth = depth < 0 ? 0 : depth;
    }
}

/* Where each asm definition sits on its line: the first occurrence of its name (".x" for a
   local label or a field), for the editor to select it. */
static void place_columns(NavIndex *index) {
    Arena scratch;
    arena_init(&scratch, 1024 * 1024);
    for (size_t i = 0; i < index->definitions.entries.count; i++) {
        Vec *list = ((MapEntry *)vec_at(&index->definitions.entries, i))->value;
        for (size_t d = 0; d < list->count; d++) {
            NavDefinition *definition = vec_at(list, d);
            if (definition->column != 0) {
                definition->column = definition->column < 0 ? 0 : definition->column;
                continue;
            }
            Str text = line_of(&scratch, definition->file, definition->line);
            bool is_dotted = str_equal(definition->kind, STR_LIT("local"))
                             || str_equal(definition->kind, STR_LIT("field"));
            Str word = definition->name;
            if (is_dotted) {
                size_t dot = word.length;
                while (dot > 0 && word.data[dot - 1] != '.') {
                    dot -= 1;
                }
                word = str_format(&scratch, ".%.*s",
                                  STR_PRINT(str_slice(word, dot, word.length)));
            }
            long found = find_word(text, word, false, false);
            definition->column = found < 0 ? 0 : character_count(text, (size_t)found);
        }
    }
    arena_free(&scratch);
}

void navigate_build(NavIndex *index, Arena *arena, const Project *project,
                    const NasmSymbolTable *tables, size_t table_count) {
    *index = (NavIndex){ .arena = arena };
    map_init(&index->definitions, arena);
    map_init(&index->labels, arena);
    map_init(&index->externs, arena);
    map_init(&index->ignore_case_names, arena);
    vec_init(&index->files, arena, sizeof(Str));
    vec_init(&index->stamps, arena, sizeof(FileStamp));

    Map field_names;            /* Struc.field -> (any) */
    map_init(&field_names, arena);
    for (size_t t = 0; t < table_count; t++) {
        for (size_t s = 0; s < tables[t].strucs.entries.count; s++) {
            const NasmStruc *struc = ((MapEntry *)vec_at(&tables[t].strucs.entries, s))->value;
            for (size_t f = 0; f < struc->fields.count; f++) {
                const NasmField *field = vec_at(&struc->fields, f);
                map_put(&field_names,
                        str_format(arena, "%.*s.%.*s", STR_PRINT(struc->name),
                                   STR_PRINT(field->name)),
                        (void *)struc);
            }
        }
    }
    for (size_t t = 0; t < table_count; t++) {
        add_table(index, &tables[t], &field_names);
    }
    for (size_t i = 0; i < index->labels.entries.count; i++) {
        Vec *list = ((MapEntry *)vec_at(&index->labels.entries, i))->value;
        qsort(list->items, list->count, sizeof(NavLabel), compare_labels);
    }
    if (project != nullptr) {
        for (size_t i = 0; i < project->c_sources.count; i++) {
            add_file(index, *(Str *)vec_at(&project->c_sources, i));
        }
        add_headers(index, project->root);
    }
    Vec c_files;                /* Str */
    vec_init(&c_files, arena, sizeof(Str));
    for (size_t i = 0; i < index->files.count; i++) {
        Str file = *(Str *)vec_at(&index->files, i);
        if (navigate_is_c_file(file)) {
            read_c_file(index, file);
            *(Str *)vec_push(&c_files) = file;
        }
    }
    place_columns(index);
    c_navigation_build(&index->c_navigation, arena, &c_files);
}

bool navigate_is_stale(const NavIndex *index) {
    for (size_t i = 0; i < index->files.count; i++) {
        FileStamp now;
        const FileStamp *then = vec_at(&index->stamps, i);
        if (!file_stamp(*(Str *)vec_at(&index->files, i), &now)
            || now.write_time != then->write_time) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ looking up */

Str navigate_enclosing_label(const NavIndex *index, Str file, int line) {
    Arena scratch;
    arena_init(&scratch, 4096);
    const Vec *list = map_get(&index->labels, path_key(&scratch, file));
    arena_free(&scratch);
    Str best = { 0 };
    for (size_t i = 0; list != nullptr && i < list->count; i++) {
        const NavLabel *label = vec_at(list, i);
        if (label->line > line) {
            break;
        }
        best = label->name;
    }
    return best;
}

/* Lines [start, end) of the non-local label that holds `line`: the scope of a local label. */
static void function_range(const NavIndex *index, Arena *arena, Str file, int line, int *start,
                           int *end) {
    const Vec *list = map_get(&index->labels, path_key(arena, file));
    *start = 1;
    *end = 1000000000;
    for (size_t i = 0; list != nullptr && i < list->count; i++) {
        const NavLabel *label = vec_at(list, i);
        if (label->line <= line) {
            *start = label->line;
        } else {
            *end = label->line;
            break;
        }
    }
}

const NavDefinition *navigate_first(const NavIndex *index, Str name) {
    const Vec *list = map_get(&index->definitions, name);
    return list != nullptr && list->count > 0 ? vec_at(list, 0) : nullptr;
}

static void add_candidate(Vec *candidates, Str name) {
    if (name.length == 0) {
        return;
    }
    for (size_t i = 0; i < candidates->count; i++) {
        if (str_equal(*(Str *)vec_at(candidates, i), name)) {
            return;
        }
    }
    *(Str *)vec_push(candidates) = name;
}

static Str without_percent(Str word) {
    size_t at = 0;
    while (at < word.length && word.data[at] == '%') {
        at += 1;
    }
    return str_slice(word, at, word.length);
}

static bool is_local_word(Str word) {
    return str_starts_with(word, STR_LIT(".")) && !str_starts_with(word, STR_LIT(".."));
}

static Str ignore_case_name(const NavIndex *index, Arena *arena, Str word) {
    const Str *name = map_get(&index->ignore_case_names, str_lower(arena, word));
    return name != nullptr ? *name : (Str){ 0 };
}

/* The names to look for, from the most specific to the most general. */
static Vec candidates_of(const NavIndex *index, Arena *arena, Str file, int line, Str word) {
    Vec candidates;
    vec_init(&candidates, arena, sizeof(Str));
    Str w = without_percent(word);
    if (is_local_word(w)) {
        Str enclosing = navigate_enclosing_label(index, file, line);
        if (enclosing.length > 0) {
            add_candidate(&candidates, str_format(arena, "%.*s%.*s", STR_PRINT(enclosing),
                                                  STR_PRINT(w)));
        }
        add_candidate(&candidates, w);
    } else {
        add_candidate(&candidates, w);
        size_t begin = 0;
        size_t end = w.length;
        while (begin < end && w.data[begin] == '.') {
            begin += 1;
        }
        while (end > begin && w.data[end - 1] == '.') {
            end -= 1;
        }
        size_t dot;
        if (str_find(str_slice(w, begin, end), STR_LIT("."), &dot)) {
            size_t first_dot;
            [[maybe_unused]] bool has_dot = str_find(w, STR_LIT("."), &first_dot);
            Str tail = str_slice(w, first_dot + 1, w.length);
            size_t last = tail.length;
            while (last > 0 && tail.data[last - 1] != '.') {
                last -= 1;
            }
            add_candidate(&candidates, str_slice(w, 0, first_dot));
            add_candidate(&candidates, str_slice(tail, last, tail.length));
        }
    }
    add_candidate(&candidates, ignore_case_name(index, arena, w));
    return candidates;
}

static int kind_priority(Str kind) {
    static const struct {
        const char *kind;
        int priority;
    } PRIORITIES[] = { { "label", 0 },  { "data", 0 },  { "local", 0 }, { "function", 0 },
                       { "equ", 1 },    { "struc", 1 }, { "field", 1 }, { "macro", 2 },
                       { "define", 2 }, { "type", 3 },  { "common", 1 } };
    for (size_t i = 0; i < sizeof PRIORITIES / sizeof PRIORITIES[0]; i++) {
        if (str_equal(kind, str_from_cstr(PRIORITIES[i].kind))) {
            return PRIORITIES[i].priority;
        }
    }
    return 5;
}

typedef struct {
    const NavDefinition *definition;
    int place;                  /* 0 the same file, 1 global, 2 the rest */
} RankedDefinition;

static int compare_str(Str a, Str b) {
    int order = memcmp(a.data, b.data, a.length < b.length ? a.length : b.length);
    return order != 0 ? order : (a.length > b.length) - (a.length < b.length);
}

static bool ranks_after(const RankedDefinition *a, const RankedDefinition *b) {
    if (a->place != b->place) {
        return a->place > b->place;
    }
    int x = kind_priority(a->definition->kind);
    int y = kind_priority(b->definition->kind);
    if (x != y) {
        return x > y;
    }
    int order = compare_str(a->definition->file, b->definition->file);
    if (order != 0) {
        return order > 0;
    }
    return a->definition->line > b->definition->line;
}

static Value *definition_value(Arena *arena, const NavDefinition *definition) {
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("name"), value_new_string(arena, definition->name));
    value_object_set(object, STR_LIT("kind"), value_new_string(arena, definition->kind));
    value_object_set(object, STR_LIT("file"), value_new_string(arena, definition->file));
    value_object_set(object, STR_LIT("line"), value_new_integer(arena, definition->line));
    value_object_set(object, STR_LIT("col"), value_new_integer(arena, definition->column));
    value_object_set(object, STR_LIT("scope"), value_new_string(arena, definition->scope));
    return object;
}

/* An asm label or data that a C file may name: the C declares it, the asm defines it. */
static bool is_asm_object(const NavDefinition *definition) {
    return !navigate_is_c_file(definition->file)
           && (str_equal(definition->kind, STR_LIT("label"))
               || str_equal(definition->kind, STR_LIT("data"))
               || str_equal(definition->kind, STR_LIT("common")));
}

static Value *c_declaration_value(Arena *arena, const CNavDeclaration *item) {
    int line;
    int column;
    c_navigation_place(item->file, item->declaration, &line, &column);
    const CDeclaration *declaration = item->declaration;
    NavDefinition definition = {
        .name = declaration->name, .kind = str_from_cstr(c_decl_kind_name(declaration->kind)),
        .file = item->file->file.path, .line = line, .column = column,
        .scope = str_from_cstr(c_navigation_scope_name(declaration)) };
    return definition_value(arena, &definition);
}

/* The definitions of a name the C reader resolved. A function or variable the C only
   declares (a prototype, extern) is usually the asm's: its labels come first. */
static Value *c_definition(const NavIndex *index, Arena *arena, const CNavResult *result) {
    Value *defs = value_new_array(arena);
    const Vec *list = map_get(&index->definitions, result->name);
    for (size_t i = 0; list != nullptr && result->is_shared && !result->has_body && i < list->count;
         i++) {
        const NavDefinition *definition = vec_at(list, i);
        if (is_asm_object(definition)) {
            value_array_push(defs, definition_value(arena, definition));
        }
    }
    for (size_t i = 0; i < result->declarations.count; i++) {
        value_array_push(defs, c_declaration_value(arena, vec_at(&result->declarations, i)));
    }
    Value *answer = value_new_object(arena);
    value_object_set(answer, STR_LIT("word"), value_new_string(arena, result->name));
    value_object_set(answer, STR_LIT("defs"), defs);
    value_object_set(answer, STR_LIT("external"), value_new_bool(arena, false));
    return answer;
}

Value *navigate_definition(const NavIndex *index, Arena *arena, Str file, int line, int column,
                           Str word) {
    Str full = file_full_path(arena, file);
    bool in_c = navigate_is_c_file(file);
    CNavResult resolved;
    if (in_c && c_navigation_resolve(&index->c_navigation, arena, full, line, column, word,
                                     &resolved)) {
        return c_definition(index, arena, &resolved);
    }
    Vec candidates = candidates_of(index, arena, file, line, word);
    for (size_t c = 0; c < candidates.count; c++) {
        Str name = *(Str *)vec_at(&candidates, c);
        const Vec *list = map_get(&index->definitions, name);
        Vec ranked;
        vec_init(&ranked, arena, sizeof(RankedDefinition));
        for (size_t i = 0; list != nullptr && i < list->count; i++) {
            const NavDefinition *definition = vec_at(list, i);
            /* In C only C definitions and asm labels count: NASM macros do not exist for the
               C compiler. */
            if (in_c && !navigate_is_c_file(definition->file) && !is_asm_object(definition)) {
                continue;
            }
            int place = file_same_path(definition->file, full)            ? 0
                        : str_equal(definition->scope, STR_LIT("global")) ? 1
                                                                          : 2;
            RankedDefinition item = { definition, place };
            size_t at = ranked.count;
            vec_push(&ranked);
            RankedDefinition *items = ranked.items;
            while (at > 0 && ranks_after(&items[at - 1], &item)) {
                items[at] = items[at - 1];
                at -= 1;
            }
            items[at] = item;
        }
        if (ranked.count == 0) {
            continue;
        }
        Value *result = value_new_object(arena);
        value_object_set(result, STR_LIT("word"), value_new_string(arena, name));
        Value *defs = value_new_array(arena);
        for (size_t i = 0; i < ranked.count; i++) {
            value_array_push(defs, definition_value(
                                       arena, ((RankedDefinition *)vec_at(&ranked, i))->definition));
        }
        value_object_set(result, STR_LIT("defs"), defs);
        value_object_set(result, STR_LIT("external"), value_new_bool(arena, false));
        return result;
    }
    Str base = without_percent(word);
    if (!in_c && c_navigation_shared(&index->c_navigation, arena, base, &resolved)) {
        return c_definition(index, arena, &resolved);   /* an asm extern defined in the C */
    }
    const Vec *externs = map_get(&index->externs, base);
    Value *result = value_new_object(arena);
    value_object_set(result, STR_LIT("word"), value_new_string(arena, base));
    value_object_set(result, STR_LIT("defs"), value_new_array(arena));
    value_object_set(result, STR_LIT("external"),
                     value_new_bool(arena, externs != nullptr && externs->count > 0));
    Value *list = value_new_array(arena);
    for (size_t i = 0; externs != nullptr && i < externs->count; i++) {
        value_array_push(list, definition_value(arena, vec_at(externs, i)));
    }
    value_object_set(result, STR_LIT("externs"), list);
    return result;
}

constexpr size_t REFERENCE_LIMIT = 2000;

typedef struct {
    Str word;
    bool no_hash;               /* '#' before it is not a usage (not for local labels) */
    bool ignore_case;
} UsagePattern;

typedef struct {
    const UsagePattern *patterns;
    size_t pattern_count;
    int start;                  /* lines [start, end) */
    int end;
    const Value *defs;          /* hits on a definition's line are marked */
} TextSearch;

static Value *hit_value(Arena *arena, Str file, int line, int column, int length, Str text,
                        bool is_definition) {
    Value *hit = value_new_object(arena);
    value_object_set(hit, STR_LIT("file"), value_new_string(arena, file));
    value_object_set(hit, STR_LIT("line"), value_new_integer(arena, line));
    value_object_set(hit, STR_LIT("col"), value_new_integer(arena, column));
    value_object_set(hit, STR_LIT("length"), value_new_integer(arena, length));
    value_object_set(hit, STR_LIT("text"), value_new_string(arena, text));
    value_object_set(hit, STR_LIT("definition"), value_new_bool(arena, is_definition));
    return hit;
}

/* The first match of a pattern on each line of `target`, outside comments; false when the
   limit was reached. */
static bool search_text(Arena *arena, Str target, const TextSearch *search, Value *hits) {
    Vec lines = navigate_lines(arena, target);
    bool is_asm = is_asm_file(arena, target);
    for (size_t n = 0; n < lines.count; n++) {
        int number = (int)n + 1;
        if (number < search->start || number >= search->end) {
            continue;
        }
        Str raw = *(Str *)vec_at(&lines, n);
        Str code = strip_comment(raw, is_asm);
        for (size_t p = 0; p < search->pattern_count; p++) {
            const UsagePattern *pattern = &search->patterns[p];
            long at = find_word(code, pattern->word, pattern->no_hash, pattern->ignore_case);
            if (at < 0) {
                continue;
            }
            bool is_definition = false;
            for (size_t d = 0; d < search->defs->items.count && !is_definition; d++) {
                const Value *def = value_array_at(search->defs, d);
                is_definition
                    = value_object_get(def, STR_LIT("line"))->integer == number
                      && file_same_path(value_object_get(def, STR_LIT("file"))->string, target);
            }
            int column = character_count(code, (size_t)at);
            int length = character_count(code, (size_t)at + pattern->word.length) - column;
            value_array_push(hits, hit_value(arena, target, number, column, length, strip(raw),
                                             is_definition));
            break;
        }
        if (hits->items.count >= REFERENCE_LIMIT) {
            return false;
        }
    }
    return true;
}

static Value *references_value(Arena *arena, Str word, Value *hits, bool is_truncated) {
    Value *result = value_new_object(arena);
    value_object_set(result, STR_LIT("word"), value_new_string(arena, word));
    value_object_set(result, STR_LIT("hits"), hits);
    value_object_set(result, STR_LIT("truncated"), value_new_bool(arena, is_truncated));
    return result;
}

/* Usages of a name the C reader resolved: the C tokens that name it and, for a function or
   variable the asm may use, the asm lines that name it. */
static Value *c_references(const NavIndex *index, Arena *arena, const CNavResult *result) {
    bool is_truncated;
    Vec usages = c_navigation_usages(&index->c_navigation, arena, result, REFERENCE_LIMIT,
                                     &is_truncated);
    Value *hits = value_new_array(arena);
    for (size_t i = 0; i < usages.count; i++) {
        const CNavUsage *usage = vec_at(&usages, i);
        value_array_push(hits, hit_value(arena, usage->file, usage->line, usage->column,
                                         usage->length, usage->text, usage->is_definition));
    }
    if (result->is_shared && !is_truncated) {
        Value *defs = value_object_get(c_definition(index, arena, result), STR_LIT("defs"));
        UsagePattern pattern = { result->name, true, false };
        TextSearch search = { &pattern, 1, 1, 1000000000, defs };
        for (size_t i = 0; i < index->files.count && !is_truncated; i++) {
            Str target = *(Str *)vec_at(&index->files, i);
            if (is_asm_file(arena, target)) {
                is_truncated = !search_text(arena, target, &search, hits);
            }
        }
    }
    return references_value(arena, result->name, hits, is_truncated);
}

Value *navigate_references(const NavIndex *index, Arena *arena, Str file, int line, int column,
                           Str word) {
    CNavResult resolved;
    if (navigate_is_c_file(file)
        && c_navigation_resolve(&index->c_navigation, arena, file_full_path(arena, file), line,
                                column, word, &resolved)) {
        return c_references(index, arena, &resolved);
    }
    Str w = without_percent(word);
    bool is_local = is_local_word(w);
    Value *found = navigate_definition(index, arena, file, line, column, word);
    Str full = value_object_get(found, STR_LIT("word"))->string;
    const Value *defs = value_object_get(found, STR_LIT("defs"));

    UsagePattern patterns[2];
    size_t pattern_count = 0;
    Vec targets;                /* Str */
    vec_init(&targets, arena, sizeof(Str));
    TextSearch search = { patterns, 0, 1, 1000000000, defs };
    if (is_local) {
        patterns[pattern_count++] = (UsagePattern){ w, false, false };
        if (str_ends_with(full, w) && !str_equal(full, w)) {
            patterns[pattern_count++] = (UsagePattern){ full, false, false };
        }
        function_range(index, arena, file, line, &search.start, &search.end);
        *(Str *)vec_push(&targets) = file_full_path(arena, file);
    } else {
        bool ignore_case = ignore_case_name(index, arena, w).length > 0;
        patterns[pattern_count++] = (UsagePattern){ full, true, ignore_case };
        for (size_t i = 0; i < index->files.count; i++) {
            *(Str *)vec_push(&targets) = *(Str *)vec_at(&index->files, i);
        }
    }
    search.pattern_count = pattern_count;

    Value *hits = value_new_array(arena);
    bool is_truncated = false;
    for (size_t t = 0; t < targets.count && !is_truncated; t++) {
        is_truncated = !search_text(arena, *(Str *)vec_at(&targets, t), &search, hits);
    }
    return references_value(arena, full, hits, is_truncated);
}
