/*
 * docs/win32_docs.c — the Win32 importer. See win32_docs.h.
 *
 * Two passes, as in Python: first every file's front matter and page name, so links can be
 * resolved to the pages of the list; then the pages, sorted by repository and path. Each page
 * is converted in an arena of its own (the HTML and its tree), freed afterwards; what the page
 * keeps is built in the caller's arena.
 */
#include "docs/win32_docs.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "docs/call_example.h"
#include "docs/html.h"
#include "docs/mediawiki.h"
#include "docs/source_page.h"
#include "docs/sources.h"
#include "docs/text.h"
#include "docs/win32_api.h"
#include "docs/win32_markdown.h"

static const char LIBRARY[] = "win32";
static const char LEARN[] = "https://learn.microsoft.com/en-us/windows/win32/";
static const char LEARN_SITE[] = "https://learn.microsoft.com/en-us";
static const char LICENSE_NOTE[] = "Microsoft Learn, CC-BY 4.0 (code: MIT)";
static const char INDEX_TITLE[] = "Win32: windows and buttons";

/* A value of the front matter: plain text, or a list ("key:" followed by "- item" lines). */
typedef struct {
    Str text;
    bool is_list;
    Vec items;                  /* Str */
} MetaValue;

/* One Markdown file of the list. */
typedef struct {
    Str repository;             /* "sdk-api" or "win32" */
    Str path;                   /* inside the repository: "sdk-api-src/content/windef/x.md" */
    Str text;
    Map meta;                   /* front matter key -> MetaValue * */
    Str name;                   /* the page name: "ShowWindow", "POINT", "WM_PAINT" */
} File;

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

static bool is_upper(char c) {
    return c >= 'A' && c <= 'Z';
}

static bool is_upper_name_char(char c) {
    return is_upper(c) || (c >= '0' && c <= '9') || c == '_';
}

static int compare_strs(Str x, Str y) {
    size_t common = x.length < y.length ? x.length : y.length;
    int order = common > 0 ? memcmp(x.data, y.data, common) : 0;
    return order != 0 ? order : (x.length > y.length) - (x.length < y.length);
}

/* ------------------------------------------------------------------ files and names */

static bool is_key_char(char c) {
    return str_is_word_char(c) || c == '.' || c == '-';
}

/* The front matter between the "---" lines: "key: value" lines and "- item" lists under the
   last key. */
static Map read_front_matter(Arena *arena, Str markdown) {
    Map meta;
    map_init(&meta, arena);
    Str text = docs_text_replace(arena, markdown, STR_LIT("\r\n"), STR_LIT("\n"));
    if (!str_starts_with(text, STR_LIT("---"))) {
        return meta;
    }
    size_t end = find_from(text, 3, STR_LIT("\n---"));
    if (end == text.length) {
        end = text.length > 3 ? text.length - 1 : 3;     /* Python's md[3:-1] */
    }
    Str body = str_slice(text, 3, end);
    Str key = STR_LIT("");
    size_t start = 0;
    for (size_t at = 0; at <= body.length; at++) {
        if (at < body.length && body.data[at] != '\n') {
            continue;
        }
        Str line = str_slice(body, start, at);
        start = at + 1;
        size_t key_end = 0;
        while (key_end < line.length && is_key_char(line.data[key_end])) {
            key_end += 1;
        }
        Str trimmed = docs_text_strip(line);
        if (key_end > 0 && char_at(line, key_end, ':')) {
            key = str_slice(line, 0, key_end);
            MetaValue *value = arena_alloc(arena, sizeof(MetaValue));
            Str plain = docs_text_strip(str_slice(line, key_end + 1, line.length));
            *value = (MetaValue){ .text = plain };
            map_put(&meta, key, value);
        } else if (key.length > 0 && str_starts_with(trimmed, STR_LIT("- "))) {
            MetaValue *value = map_get(&meta, key);
            if (!value->is_list) {
                value->is_list = true;
                vec_init(&value->items, arena, sizeof(Str));
                if (value->text.length > 0) {
                    *(Str *)vec_push(&value->items) = value->text;
                }
            }
            *(Str *)vec_push(&value->items) =
                docs_text_strip(str_slice(trimmed, 2, trimmed.length));
        }
    }
    return meta;
}

/* A plain front matter value, or `fallback` when the key is missing. */
static Str meta_text(const File *file, const char *key, Str fallback) {
    const MetaValue *value = map_get(&file->meta, str_from_cstr(key));
    return value != nullptr && !value->is_list ? value->text : fallback;
}

/* The file name of a path without its extension (pathlib's stem; both slashes separate). */
static Str stem_of(Str path) {
    size_t start = path.length;
    while (start > 0 && path.data[start - 1] != '/' && path.data[start - 1] != '\\') {
        start -= 1;
    }
    Str name = str_slice(path, start, path.length);
    for (size_t dot = name.length; dot-- > 1;) {
        if (name.data[dot] == '.') {
            return str_slice(name, 0, dot);
        }
    }
    return name;
}

/* A message title ("WM_PAINT message", "BN_CLICKED notification code"): its name. */
static bool message_name(Str title, Str *name) {
    size_t end = is_upper(title.length > 0 ? title.data[0] : '\0') ? 1 : 0;
    while (end > 0 && end < title.length && is_upper_name_char(title.data[end])) {
        end += 1;
    }
    if (end < 2 || !is_space_at(title, end)) {
        return false;
    }
    Str rest = str_slice(title, skip_spaces(title, end), title.length);
    if (!str_starts_with(rest, STR_LIT("message"))
        && !str_starts_with(rest, STR_LIT("notification code"))) {
        return false;
    }
    *name = str_slice(title, 0, end);
    return true;
}

/* The name of a page: an API page's UID after the dot ("NF:winuser.ShowWindow"), without
   the "tag" of a structure; a message's name; otherwise the title without a final
   "(...)", spaces made '_'. */
static Str page_name(Arena *arena, const File *file) {
    Str base = stem_of(file->path);
    if (str_equal(file->repository, STR_LIT("sdk-api"))) {
        Str uid = meta_text(file, "UID", STR_LIT(""));
        size_t dot;
        Str name = str_find(uid, STR_LIT("."), &dot) ? str_slice(uid, dot + 1, uid.length) : base;
        if (str_starts_with(uid, STR_LIT("NS:")) && str_starts_with(name, STR_LIT("tag"))) {
            name = str_slice(name, 3, name.length);
        }
        return name;
    }
    Str title = meta_text(file, "title", base);
    Str name;
    if (message_name(title, &name)) {
        return name;
    }
    size_t open;
    if (str_ends_with(title, STR_LIT(")")) && str_find(title, STR_LIT("("), &open)
        && open + 1 < title.length) {
        size_t start = open;
        while (start > 0 && docs_text_is_space((unsigned char)title.data[start - 1])) {
            start -= 1;
        }
        title = str_slice(title, 0, start);
    }
    name = docs_text_replace_spaces(arena, title, STR_LIT("_"));
    while (char_at(name, 0, '_')) {
        name = str_slice(name, 1, name.length);
    }
    while (name.length > 0 && name.data[name.length - 1] == '_') {
        name.length -= 1;
    }
    return name;
}

/* ------------------------------------------------------------------ links */

typedef struct {
    const Map *by_stem;         /* lower-case file stem -> File * */
    Str path;                   /* the page's file, for relative links */
} LinkContext;

/* An href of a page: another page of the list ("win32/ShowWindow"; an ANSI name finds the
   wide page), or the address on Learn; empty for anchors inside the page and mail. */
static Str learn_link(void *context, Arena *arena, Str href) {
    const LinkContext *link = context;
    if (str_starts_with(href, STR_LIT("http://")) || str_starts_with(href, STR_LIT("https://"))) {
        return str_copy(arena, href);
    }
    if (char_at(href, 0, '#') || str_starts_with(href, STR_LIT("mailto:"))) {
        return STR_LIT("");
    }
    size_t hash = find_from(href, 0, STR_LIT("#"));
    Str target = str_slice(href, 0, hash);
    Str anchor = hash < href.length ? str_slice(href, hash + 1, href.length) : STR_LIT("");
    Str base = str_lower(arena, stem_of(target));
    const File *file = base.length > 0 ? map_get(link->by_stem, base) : nullptr;
    if (file == nullptr && str_ends_with(base, STR_LIT("a"))) {
        Str wide = str_format(arena, "%.*sw", (int)base.length - 1, base.data);
        file = map_get(link->by_stem, wide);
    }
    if (file != nullptr) {
        return str_format(arena, "%s/%.*s", LIBRARY, STR_PRINT(file->name));
    }
    Str url;
    if (char_at(target, 0, '/')) {
        static const char DESKTOP[] = "/windows/desktop/";
        url = str_starts_with(target, STR_LIT(DESKTOP))
                  ? str_format(arena, "%s/windows/win32/%.*s", LEARN_SITE,
                               STR_PRINT(str_slice(target, strlen(DESKTOP), target.length)))
                  : str_format(arena, "%s%.*s", LEARN_SITE, STR_PRINT(target));
    } else {
        Str folder = file_folder_of(link->path);
        folder = docs_text_replace(arena, folder, STR_LIT("\\"), STR_LIT("/"));
        folder = docs_text_replace(arena, folder, STR_LIT("desktop-src"), STR_LIT(""));
        while (char_at(folder, 0, '/')) {
            folder = str_slice(folder, 1, folder.length);
        }
        while (folder.length > 0 && folder.data[folder.length - 1] == '/') {
            folder.length -= 1;
        }
        folder = str_lower(arena, folder);
        const char *slash = folder.length > 0 && target.length > 0 ? "/" : "";
        url = str_format(arena, "%s%.*s%s%.*s", LEARN, STR_PRINT(folder), slash, STR_PRINT(target));
    }
    if (str_ends_with(url, STR_LIT(".md"))) {
        url.length -= 3;
    }
    return anchor.length > 0 ? str_format(arena, "%.*s#%.*s", STR_PRINT(url), STR_PRINT(anchor))
                             : url;
}

/* ------------------------------------------------------------------ blocks */

static void add_span(Vec *spans, Str text, Str link) {
    *(DocsSpan *)vec_push(spans) = (DocsSpan){ text, DOCS_FORMAT_PLAIN, link };
}

static DocsBlock *heading_block(Arena *arena, int level, Str id, Str title) {
    DocsBlock *heading = docs_block_new(arena, DOCS_BLOCK_HEADING);
    heading->level = level;
    heading->id = id;
    add_span(&heading->spans, title, STR_LIT(""));
    return heading;
}

static DocsBlock *paragraph_block(Arena *arena, Str text, Str link) {
    DocsBlock *paragraph = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    add_span(&paragraph->spans, text, link);
    return paragraph;
}

static DocsBlock *block_at(const Vec *blocks, size_t index) {
    return *(DocsBlock **)vec_at(blocks, index);
}

/* An example with "official" before "variants", as the Win32 pages write it. */
static DocsBlock *example_block(Arena *arena, Str c_text, Str nasm, Vec notes, bool is_official) {
    DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_EXAMPLE);
    DocsExampleVariant *c_variant = vec_push(&block->variants);
    *c_variant = (DocsExampleVariant){ STR_LIT("c"), c_text };
    DocsExampleVariant *nasm_variant = vec_push(&block->variants);
    *nasm_variant = (DocsExampleVariant){ STR_LIT("nasm"), nasm };
    block->notes = notes;
    block->is_official = is_official;
    block->is_official_first = true;
    return block;
}

static bool has_word(Str text, Str word) {
    for (size_t at = 0; at + word.length <= text.length; at++) {
        if (str_starts_with(str_slice(text, at, text.length), word)
            && str_is_word_boundary(text, at) && str_is_word_boundary(text, at + word.length)) {
            return true;
        }
    }
    return false;
}

/* "name = value," or "name = value)" ending a line (\w+\s*=\s*\w+\s*[,)]\s*$): a C++ default
   argument. Every part takes as much as it can and could not end anywhere else, so trying
   from the end of each word is enough. */
static bool has_default_argument(Str code) {
    for (size_t at = 0; at < code.length; at++) {
        if (!str_is_word_char(code.data[at]) || (at + 1 < code.length
                                                 && str_is_word_char(code.data[at + 1]))) {
            continue;
        }
        size_t equals = skip_spaces(code, at + 1);
        if (!char_at(code, equals, '=')) {
            continue;
        }
        size_t value = skip_spaces(code, equals + 1);
        size_t value_end = value;
        while (value_end < code.length && str_is_word_char(code.data[value_end])) {
            value_end += 1;
        }
        size_t close = skip_spaces(code, value_end);
        if (value_end == value || !(char_at(code, close, ',') || char_at(code, close, ')'))) {
            continue;
        }
        size_t line_end = close + 1;
        while (line_end < code.length && code.data[line_end] != '\n'
               && is_space_at(code, line_end)) {
            line_end += docs_text_space_length(code, line_end);
        }
        if (line_end >= code.length || code.data[line_end] == '\n') {
            return true;
        }
    }
    return false;
}

/* Whether an official sample is C++ rather than C: then it stays a plain code block. */
static bool is_cpp(Str code) {
    static const char *const WORDS[] = { "class", "template", "this", "new", "namespace" };
    size_t ignored;
    if (str_find(code, STR_LIT("::"), &ignored)) {
        return true;
    }
    for (size_t i = 0; i < sizeof WORDS / sizeof WORDS[0]; i++) {
        if (has_word(code, str_from_cstr(WORDS[i]))) {
            return true;
        }
    }
    return has_default_argument(code);
}

/* The call example of a function page. The page's own C sample (the first C code under an
   "Example..." heading, with no heading in between, and plain C) becomes the C variant in
   place: then nullptr comes back, as there is nothing to insert. */
static DocsBlock *function_example(Arena *arena, Vec *blocks, const DocsPrototype *prototype,
                                   DocsTypes *types) {
    Str nasm = STR_LIT("");
    Str reason;
    if (!docs_call_example_win64(arena, prototype, types, &nasm, &reason)) {
        nasm = STR_LIT("");
    }
    Vec notes = docs_win32_call_notes(arena, nasm);
    size_t heading = 0;
    while (heading < blocks->count) {
        const DocsBlock *block = block_at(blocks, heading);
        if (block->kind == DOCS_BLOCK_HEADING && str_starts_with(block->id, STR_LIT("example"))) {
            break;
        }
        heading += 1;
    }
    if (heading < blocks->count) {
        size_t code = heading + 1;
        bool crosses_heading = false;
        while (code < blocks->count) {
            const DocsBlock *block = block_at(blocks, code);
            if (block->kind == DOCS_BLOCK_CODE && str_equal(block->language, STR_LIT("c"))) {
                break;
            }
            crosses_heading = crosses_heading || block->kind == DOCS_BLOCK_HEADING;
            code += 1;
        }
        if (code < blocks->count && !crosses_heading && !is_cpp(block_at(blocks, code)->text)) {
            Str sample = block_at(blocks, code)->text;
            *(DocsBlock **)vec_at(blocks, code) = example_block(arena, sample, nasm, notes, true);
            return nullptr;
        }
    }
    return example_block(arena, docs_call_example_c(arena, prototype), nasm, notes, false);
}

/* Whether a code block starts with the #define of `name` (^\s*#define\s+NAME\b). */
static bool defines(Str code, Str name) {
    size_t at = skip_spaces(code, 0);
    if (!str_starts_with(str_slice(code, at, code.length), STR_LIT("#define"))) {
        return false;
    }
    size_t start = at + strlen("#define");
    size_t word = skip_spaces(code, start);
    return word > start && str_starts_with(str_slice(code, word, code.length), name)
           && (word + name.length == code.length
               || !str_is_word_char(code.data[word + name.length]));
}

/* The #define/equ example of a message page; the page's own #define becomes the C variant in
   place, and then nullptr comes back. */
static DocsBlock *constant_example(Arena *arena, Vec *blocks, Str name, uint32_t value) {
    Str hex = str_format(arena, "0x%04X", value);
    Str equ = str_format(arena, "%.*s equ %.*s", STR_PRINT(name), STR_PRINT(hex));
    for (size_t k = 0; k < blocks->count; k++) {
        const DocsBlock *block = block_at(blocks, k);
        if (block->kind == DOCS_BLOCK_CODE && defines(block->text, name)) {
            *(DocsBlock **)vec_at(blocks, k) = example_block(
                arena, docs_text_strip(block->text), equ, docs_win32_constant_notes(arena), true);
            return nullptr;
        }
    }
    Str define = str_format(arena, "#define %.*s %.*s", STR_PRINT(name), STR_PRINT(hex));
    return example_block(arena, define, equ, docs_win32_constant_notes(arena), false);
}

/* ------------------------------------------------------------------ pages */

/* "WS_BORDER", "BS_3STATE": a whole word made of an upper-case prefix, '_' and the rest
   (\b[A-Z]{2,}_[A-Z0-9_]+\b). */
static bool is_constant_name(Str word) {
    size_t letters = 0;
    while (letters < word.length && is_upper(word.data[letters])) {
        letters += 1;
    }
    if (letters < 2 || !char_at(word, letters, '_') || letters + 1 == word.length) {
        return false;
    }
    for (size_t at = letters + 1; at < word.length; at++) {
        if (!is_upper_name_char(word.data[at])) {
            return false;
        }
    }
    return true;
}

/* The constants named in the first column of the page's tables, as index terms. */
static void add_table_keywords(Arena *arena, DocsSourcePage *page) {
    for (size_t b = 0; b < page->blocks.count; b++) {
        const DocsBlock *block = block_at(&page->blocks, b);
        for (size_t r = 0; block->kind == DOCS_BLOCK_TABLE && r < block->rows.count; r++) {
            const Vec *row = vec_at(&block->rows, r);
            if (row->count == 0) {
                continue;
            }
            Str text = docs_spans_text(arena, vec_at(row, 0));
            size_t at = 0;
            while (at < text.length) {
                if (!str_is_word_char(text.data[at])) {
                    at += 1;
                    continue;
                }
                size_t end = at;
                while (end < text.length && str_is_word_char(text.data[end])) {
                    end += 1;
                }
                Str word = str_slice(text, at, end);
                if (is_constant_name(word)) {
                    *(Str *)vec_push(&page->keywords) =
                        str_format(arena, "@%.*s", STR_PRINT(str_lower(arena, word)));
                }
                at = end;
            }
        }
    }
}

static bool is_identifier(Str text) {
    if (text.length == 0 || !(text.data[0] == '_' || ((text.data[0] | 0x20) >= 'a'
                                                      && (text.data[0] | 0x20) <= 'z'))) {
        return false;
    }
    for (size_t at = 1; at < text.length; at++) {
        if (!str_is_word_char(text.data[at])) {
            return false;
        }
    }
    return true;
}

static void add_alias(Vec *aliases, Str alias) {
    for (size_t i = 0; i < aliases->count; i++) {
        if (str_equal(*(Str *)vec_at(aliases, i), alias)) {
            return;
        }
    }
    *(Str *)vec_push(aliases) = alias;
}

/* Other names of the page (api_name, f1_keywords: "PPOINT", "tagPOINT"), without the ANSI
   twin of a wide function; a wide function or structure is also found without its 'W'. */
static Vec page_aliases(Arena *arena, const File *file, bool is_function, bool is_struct) {
    static const char *const KEYS[] = { "api_name", "f1_keywords" };
    Str name = file->name;
    Vec aliases;
    vec_init(&aliases, arena, sizeof(Str));
    for (size_t k = 0; k < 2; k++) {
        const MetaValue *value = map_get(&file->meta, str_from_cstr(KEYS[k]));
        if (value == nullptr) {
            continue;
        }
        size_t count = value->is_list ? value->items.count : value->text.length > 0 ? 1 : 0;
        for (size_t i = 0; i < count; i++) {
            Str alias = value->is_list ? *(Str *)vec_at(&value->items, i) : value->text;
            size_t slash = alias.length;
            while (slash > 0 && alias.data[slash - 1] != '/') {
                slash -= 1;
            }
            alias = docs_text_strip(str_slice(alias, slash, alias.length));
            bool is_ansi_twin = str_ends_with(alias, STR_LIT("A"))
                                && str_ends_with(name, STR_LIT("W")) && alias.length == name.length
                                && memcmp(alias.data, name.data, name.length - 1) == 0;
            if (is_identifier(alias) && !str_equal(alias, name) && !is_ansi_twin) {
                *(Str *)vec_push(&aliases) = alias;
            }
        }
    }
    bool is_wide = str_ends_with(name, STR_LIT("W"));
    Str narrow = str_slice(name, 0, name.length - (is_wide ? 1 : 0));
    bool has_narrow = false;
    for (size_t i = 0; i < aliases.count; i++) {
        has_narrow = has_narrow || str_equal(*(Str *)vec_at(&aliases, i), narrow);
    }
    if (is_wide && !has_narrow && is_function) {
        *(Str *)vec_push(&aliases) = narrow;
    }
    if (is_wide && is_struct) {
        *(Str *)vec_push(&aliases) = narrow;
    }
    Vec unique;
    vec_init(&unique, arena, sizeof(Str));
    for (size_t i = 0; i < aliases.count; i++) {
        add_alias(&unique, *(Str *)vec_at(&aliases, i));
    }
    return unique;
}

/* The title without the header name Learn appends: "ShowWindow function (winuser.h)". */
static Str page_title(Str title) {
    static const char *const HEADERS[] = {
        "(winuser)", "(windef)", "(libloaderapi)", "(winuser.h)", "(Winuser.h)", "(windef.h)",
    };
    for (size_t i = 0; i < sizeof HEADERS / sizeof HEADERS[0]; i++) {
        if (str_ends_with(title, str_from_cstr(HEADERS[i]))) {
            title.length -= strlen(HEADERS[i]);
            break;
        }
    }
    return docs_text_strip(title);
}

/* The page's address on Learn. */
static Str learn_address(Arena *arena, const File *file) {
    if (str_equal(file->repository, STR_LIT("sdk-api"))) {
        size_t content = find_from(file->path, 0, STR_LIT("content/"));
        Str rest = str_slice(file->path, content + strlen("content/"), file->path.length);
        rest = docs_text_replace(arena, rest, STR_LIT(".md"), STR_LIT(""));
        return str_format(arena, "%sapi/%.*s", LEARN, STR_PRINT(rest));
    }
    Str rest = docs_text_replace(arena, file->path, STR_LIT("desktop-src/"), STR_LIT(""));
    rest = docs_text_replace(arena, rest, STR_LIT(".md"), STR_LIT(""));
    return str_format(arena, "%s%.*s", LEARN, STR_PRINT(str_lower(arena, rest)));
}

/* What the declarations add to a page: its kind, Syntax and example. */
typedef struct {
    Str kind;
    Str syntax;                 /* empty: none */
    DocsBlock *example;         /* nullptr: none to insert */
} Additions;

static Additions page_additions(Arena *arena, const File *file, Vec *blocks, DocsTypes *types) {
    Additions additions = { .kind = STR_LIT("page"), .syntax = STR_LIT("") };
    DocsPrototype prototype;
    Str c_text;
    Str nasm;
    Vec notes;
    uint32_t value;
    if (docs_win32_function(arena, file->name, &prototype, &additions.syntax)) {
        additions.kind = STR_LIT("function");
        additions.example = function_example(arena, blocks, &prototype, types);
    } else if (docs_win32_struct(arena, file->name, types, &c_text, &nasm, &notes)) {
        additions.kind = STR_LIT("struct");
        additions.example = example_block(arena, c_text, nasm, notes, false);
    } else if (docs_win32_callback(file->name).length > 0) {
        additions.kind = STR_LIT("callback");
        additions.syntax = docs_win32_callback(file->name);
    } else if (docs_win32_constant(file->name, &value)) {
        additions.kind = STR_LIT("message");
        additions.example = constant_example(arena, blocks, file->name, value);
    }
    return additions;
}

static DocsSourcePage *convert_file(Arena *arena, const File *file, const Map *by_stem,
                                    DocsTypes *types) {
    Arena scratch;
    arena_init(&scratch, 1 << 20);
    Str body = docs_win32_markdown_html(&scratch, file->text);
    Str html = str_format(&scratch, "<div>%.*s</div>", STR_PRINT(body));
    DocsHtmlNode *root = docs_html_tree(&scratch, html);
    LinkContext context = { by_stem, file->path };
    DocsMediawiki wiki;
    docs_mediawiki_init(&wiki, arena, &scratch, &context, learn_link);
    Vec converted = *docs_mediawiki_blocks(&wiki, docs_html_node_child(root, 0));
    arena_free(&scratch);

    Additions additions = page_additions(arena, file, &converted, types);
    Str title = page_title(meta_text(file, "title", file->name));
    Vec blocks;
    vec_init(&blocks, arena, sizeof(DocsBlock *));
    *(DocsBlock **)vec_push(&blocks) = heading_block(arena, 1, STR_LIT(""), title);
    size_t first_heading = 0;
    while (first_heading < converted.count
           && block_at(&converted, first_heading)->kind != DOCS_BLOCK_HEADING) {
        first_heading += 1;
    }
    for (size_t k = 0; k <= converted.count; k++) {
        if (k == first_heading) {
            if (additions.syntax.length > 0) {
                *(DocsBlock **)vec_push(&blocks) =
                    heading_block(arena, 2, STR_LIT("syntax"), STR_LIT("Syntax"));
                DocsBlock *code = docs_block_new(arena, DOCS_BLOCK_CODE);
                code->language = STR_LIT("c");
                code->text = additions.syntax;
                *(DocsBlock **)vec_push(&blocks) = code;
            }
            if (additions.example != nullptr) {
                bool is_function = str_equal(additions.kind, STR_LIT("function"));
                Str heading = is_function ? STR_LIT("Example") : STR_LIT("Definition");
                *(DocsBlock **)vec_push(&blocks) =
                    heading_block(arena, 2, STR_LIT("example"), heading);
                *(DocsBlock **)vec_push(&blocks) = additions.example;
            }
        }
        if (k < converted.count) {
            *(DocsBlock **)vec_push(&blocks) = block_at(&converted, k);
        }
    }
    Str address = learn_address(arena, file);
    DocsBlock *source = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    add_span(&source->spans, STR_LIT("Source: "), STR_LIT(""));
    add_span(&source->spans, address, address);
    add_span(&source->spans, str_format(arena, " \u00b7 %s", LICENSE_NOTE), STR_LIT(""));
    *(DocsBlock **)vec_push(&blocks) = source;

    Str id = str_format(arena, "%s/%.*s", LIBRARY, STR_PRINT(file->name));
    DocsSourcePage *page = docs_source_page_new(arena, id, str_from_cstr(LIBRARY), title,
                                                additions.kind);
    page->signature = docs_text_replace(arena, additions.syntax, STR_LIT("\n"), STR_LIT(" "));
    page->blocks = blocks;
    Vec *keywords = &page->keywords;
    Str lower_name = str_lower(arena, file->name);
    *(Str *)vec_push(keywords) = str_format(arena, "!%.*s", STR_PRINT(lower_name));
    Vec aliases = page_aliases(arena, file, str_equal(additions.kind, STR_LIT("function")),
                               str_equal(additions.kind, STR_LIT("struct")));
    for (size_t i = 0; i < aliases.count; i++) {
        Str alias = str_lower(arena, *(Str *)vec_at(&aliases, i));
        *(Str *)vec_push(keywords) = str_format(arena, "!%.*s", STR_PRINT(alias));
    }
    *(Str *)vec_push(keywords) = str_format(arena, "~%.*s", STR_PRINT(title));
    add_table_keywords(arena, page);
    return page;
}

/* ------------------------------------------------------------------ the index */

typedef struct {
    const DocsSourcePage *page;
    Str lower_title;
    size_t order;
} IndexEntry;

/* By title, ignoring case; equal titles keep their order (Python's sort is stable). */
static int compare_entries(const void *a, const void *b) {
    const IndexEntry *x = a;
    const IndexEntry *y = b;
    int order = compare_strs(x->lower_title, y->lower_title);
    return order != 0 ? order : (x->order > y->order) - (x->order < y->order);
}

static DocsSourcePage *index_page(Arena *arena, const Vec *pages) {
    static const char *const GROUPS[][2] = {
        { "Functions", "function" },  { "Structures", "struct" },  { "Callbacks", "callback" },
        { "Messages and notifications", "message" },  { "Other", "page" },
    };
    Vec entries;
    vec_init(&entries, arena, sizeof(IndexEntry));
    for (size_t i = 0; i < pages->count; i++) {
        const DocsSourcePage *page = *(DocsSourcePage **)vec_at(pages, i);
        *(IndexEntry *)vec_push(&entries) = (IndexEntry){ page, str_lower(arena, page->title), i };
    }
    qsort(entries.items, entries.count, sizeof(IndexEntry), compare_entries);

    Str title = str_from_cstr(INDEX_TITLE);
    DocsSourcePage *index = docs_source_page_new(arena, str_format(arena, "%s/index", LIBRARY),
                                                 str_from_cstr(LIBRARY), title, STR_LIT("index"));
    *(DocsBlock **)vec_push(&index->blocks) = heading_block(arena, 1, STR_LIT(""), title);
    *(DocsBlock **)vec_push(&index->blocks) = paragraph_block(
        arena,
        STR_LIT("Basic Win32 window and button reference. NASM blocks use the Microsoft x64 "
                "calling convention (the only one Win32 has)."),
        STR_LIT(""));
    for (size_t g = 0; g < sizeof GROUPS / sizeof GROUPS[0]; g++) {
        Str kind = str_from_cstr(GROUPS[g][1]);
        DocsBlock *list = docs_block_new(arena, DOCS_BLOCK_LIST);
        for (size_t i = 0; i < entries.count; i++) {
            const DocsSourcePage *page = ((IndexEntry *)vec_at(&entries, i))->page;
            if (!str_equal(page->kind, kind)) {
                continue;
            }
            Vec *item = arena_alloc(arena, sizeof(Vec));
            vec_init(item, arena, sizeof(DocsBlock *));
            *(DocsBlock **)vec_push(item) = paragraph_block(arena, page->title, page->id);
            *(Vec **)vec_push(&list->items) = item;
        }
        if (list->items.count > 0) {
            *(DocsBlock **)vec_push(&index->blocks) =
                heading_block(arena, 2, kind, str_from_cstr(GROUPS[g][0]));
            *(DocsBlock **)vec_push(&index->blocks) = list;
        }
    }
    *(Str *)vec_push(&index->keywords) = STR_LIT("win32");
    *(Str *)vec_push(&index->keywords) = STR_LIT("windows api");
    *(Str *)vec_push(&index->keywords) = STR_LIT("winapi");
    return index;
}

/* ------------------------------------------------------------------ import */

static int compare_files(const void *a, const void *b) {
    const File *x = *(const File *const *)a;
    const File *y = *(const File *const *)b;
    int order = compare_strs(x->repository, y->repository);
    return order != 0 ? order : compare_strs(x->path, y->path);
}

bool docs_win32_import(Arena *arena, Str path, [[maybe_unused]] Str version, Vec *pages,
                       Error *error) {
    const DocsSource *source = docs_source_find(STR_LIT("win32"));
    Vec files;                  /* File *, in the source's order */
    vec_init(&files, arena, sizeof(File *));
    Map by_stem;
    map_init(&by_stem, arena);
    for (size_t i = 0; i < source->file_count; i++) {
        const DocsSourceFile *pinned = &source->files[i];
        File *file = arena_alloc(arena, sizeof(File));
        size_t ignored;
        bool is_api = str_find(str_from_cstr(pinned->base_url), STR_LIT("sdk-api"), &ignored);
        *file = (File){
            .repository = is_api ? STR_LIT("sdk-api") : STR_LIT("win32"),
            .path = str_from_cstr(pinned->path),
        };
        if (!file_read_all(arena, file_join(arena, path, file->path), &file->text, error)) {
            return false;
        }
        file->meta = read_front_matter(arena, file->text);
        file->name = page_name(arena, file);
        map_put(&by_stem, str_lower(arena, stem_of(file->path)), file);
        *(File **)vec_push(&files) = file;
    }
    qsort(files.items, files.count, sizeof(File *), compare_files);

    DocsTypes types;
    docs_win32_types(&types, arena);
    vec_init(pages, arena, sizeof(DocsSourcePage *));
    for (size_t i = 0; i < files.count; i++) {
        const File *file = *(File **)vec_at(&files, i);
        *(DocsSourcePage **)vec_push(pages) = convert_file(arena, file, &by_stem, &types);
    }
    DocsSourcePage *index = index_page(arena, pages);
    *(DocsSourcePage **)vec_push(pages) = index;
    return true;
}
