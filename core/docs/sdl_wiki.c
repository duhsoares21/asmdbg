/*
 * docs/sdl_wiki.c — the SDL wiki importer. See sdl_wiki.h.
 *
 * Reading happens in two passes, as in Python: first every file's kind and Syntax block, so
 * the types of all type pages are known; then the pages, in order, each one's Markdown turned
 * into blocks, its links resolved to other pages of the archive, and function pages given
 * their call example.
 */
#include "docs/sdl_wiki.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "docs/c_text.h"
#include "docs/call_example.h"
#include "docs/markdown.h"
#include "docs/source_page.h"
#include "docs/text.h"
#include "docs/zip.h"

static const char WIKI[] = "https://wiki.libsdl.org/";
static const char WIKI_HTTP[] = "http://wiki.libsdl.org/";
static const char LICENSE_NOTE[] = "SDL Wiki, CC-BY 4.0 (code examples: public domain)";

/* The wiki's folders and the library (and page id prefix) each becomes. */
static const char *const FOLDERS[] = { "SDL3", "SDL3_ttf", "SDL3_image", "SDL3_mixer" };
static const char *const LIBRARIES[] = { "sdl3", "sdl3_ttf", "sdl3_image", "sdl3_mixer" };

/* Types of other APIs that appear in prototypes (Vulkan, OpenXR, WebGPU): 8-byte handles. */
static const DocsScalar EXTERNAL_TYPES[] = {
    { "VkInstance", 8, DOCS_TYPE_POINTER, false },
    { "VkSurfaceKHR", 8, DOCS_TYPE_POINTER, false },
    { "VkPhysicalDevice", 8, DOCS_TYPE_POINTER, false },
    { "VkDevice", 8, DOCS_TYPE_POINTER, false },
    { "VkQueue", 8, DOCS_TYPE_POINTER, false },
    { "VkAllocationCallbacks", 8, DOCS_TYPE_POINTER, false },
    { "XrInstance", 8, DOCS_TYPE_POINTER, false },
    { "XrSession", 8, DOCS_TYPE_POINTER, false },
    { "XrSwapchain", 8, DOCS_TYPE_POINTER, false },
    { "XrSystemId", 8, DOCS_TYPE_POINTER, false },
    { "PFN_xrGetInstanceProcAddr", 8, DOCS_TYPE_POINTER, false },
    { "PFN_vkGetInstanceProcAddr", 8, DOCS_TYPE_POINTER, false },
    { "WGPUInstance", 8, DOCS_TYPE_POINTER, false },
    { "WGPUSurface", 8, DOCS_TYPE_POINTER, false },
    { "WGPUDevice", 8, DOCS_TYPE_POINTER, false },
    { "WGPUAdapter", 8, DOCS_TYPE_POINTER, false },
    { "XrResult", 4, DOCS_TYPE_INTEGER, true },
};

/* The category of the footer that gives a page its kind, first match wins. */
static const char *const KIND_CATEGORIES[][2] = {
    { "CategoryAPIFunction", "function" },     { "CategoryAPIStruct", "struct" },
    { "CategoryAPIEnum", "enum" },             { "CategoryAPIDatatype", "datatype" },
    { "CategoryAPIMacro", "macro" },           { "CategoryAPIEnumerators", "enumerator" },
    { "CategoryAPICategory", "category" },
};

static constexpr size_t FOLDER_COUNT = sizeof FOLDERS / sizeof FOLDERS[0];

static int folder_index(Str folder) {
    for (size_t i = 0; i < FOLDER_COUNT; i++) {
        if (str_equal(folder, str_from_cstr(FOLDERS[i]))) {
            return (int)i;
        }
    }
    return -1;
}

static bool char_at(Str text, size_t at, char c) {
    return at < text.length && text.data[at] == c;
}

static size_t skip_spaces(Str text, size_t at) {
    size_t length;
    while (at < text.length && (length = docs_text_space_length(text, at)) > 0) {
        at += length;
    }
    return at;
}

static size_t find_from(Str text, size_t from, Str needle) {
    size_t found;
    if (from <= text.length && str_find(str_slice(text, from, text.length), needle, &found)) {
        return from + found;
    }
    return text.length;
}

static size_t next_line(Str text, size_t at) {
    while (at < text.length && text.data[at] != '\n') {
        at += 1;
    }
    return at + 1;
}

static bool is_identifier_start(char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static size_t skip_word(Str text, size_t at) {
    while (at < text.length && str_is_word_char(text.data[at])) {
        at += 1;
    }
    return at;
}

/* ------------------------------------------------------------------ reading the files */

/* "\n----\n" (four dashes or more) at or after `from`: where its '\n' is, and where the line
   after it starts; text.length when there is none. */
static size_t footer_rule(Str text, size_t from, size_t *after) {
    for (size_t at = from; at < text.length; at++) {
        if (text.data[at] != '\n') {
            continue;
        }
        size_t end = at + 1;
        while (char_at(text, end, '-')) {
            end += 1;
        }
        if (end - at - 1 >= 4 && char_at(text, end, '\n')) {
            *after = end + 1;
            return at;
        }
    }
    *after = text.length;
    return text.length;
}

/* The "[CategoryXxx]" names after the footer rule. */
static Vec categories_of(Arena *arena, Str text) {
    Vec categories;
    vec_init(&categories, arena, sizeof(Str));
    size_t start;
    if (footer_rule(text, 0, &start) == text.length) {
        return categories;
    }
    static const char MARK[] = "[Category";
    for (size_t at = find_from(text, start, STR_LIT(MARK)); at < text.length;
         at = find_from(text, at + 1, STR_LIT(MARK))) {
        size_t end = skip_word(text, at + 9);
        if (end > at + 9 && char_at(text, end, ']')) {
            *(Str *)vec_push(&categories) = str_slice(text, at + 1, end);
        }
    }
    return categories;
}

static Str kind_of(const Vec *categories) {
    for (size_t k = 0; k < sizeof KIND_CATEGORIES / sizeof KIND_CATEGORIES[0]; k++) {
        for (size_t i = 0; i < categories->count; i++) {
            if (str_equal(*(Str *)vec_at(categories, i), str_from_cstr(KIND_CATEGORIES[k][0]))) {
                return str_from_cstr(KIND_CATEGORIES[k][1]);
            }
        }
    }
    return STR_LIT("page");
}

/* The code of the first "## Syntax" heading followed, after blank lines, by a ``` or ```c
   fence. */
static bool syntax_of(Str text, Str *syntax) {
    static const char HEADING[] = "## Syntax";
    for (size_t line = 0; line < text.length; line = next_line(text, line)) {
        if (!str_starts_with(str_slice(text, line, text.length), STR_LIT(HEADING))) {
            continue;
        }
        size_t after = line + strlen(HEADING);
        size_t fence = skip_spaces(text, after);
        if (fence == after || text.data[fence - 1] != '\n'
            || !str_starts_with(str_slice(text, fence, text.length), STR_LIT("```"))) {
            continue;
        }
        size_t body = fence + 3;
        if (char_at(text, body, 'c') && char_at(text, body + 1, '\n')) {
            body += 2;
        } else if (char_at(text, body, '\n')) {
            body += 1;
        } else {
            continue;
        }
        size_t close = find_from(text, body, STR_LIT("```"));
        if (close < text.length) {
            *syntax = str_slice(text, body, close);
            return true;
        }
    }
    return false;
}

/* "sdlwiki-x/SDL3_ttf/TTF_Init.md" -> folder "SDL3_ttf", name "TTF_Init". */
static bool split_entry_name(Str entry, Str *folder, Str *name) {
    size_t first = find_from(entry, 0, STR_LIT("/"));
    size_t second = find_from(entry, first + 1, STR_LIT("/"));
    if (first == 0 || first == entry.length || second == entry.length
        || find_from(entry, second + 1, STR_LIT("/")) != entry.length
        || !str_ends_with(entry, STR_LIT(".md")) || entry.length - second - 1 <= 3) {
        return false;
    }
    *folder = str_slice(entry, first + 1, second);
    *name = str_slice(entry, second + 1, entry.length - 3);
    return folder_index(*folder) >= 0;
}

bool docs_sdl_wiki_read(Arena *arena, Str path, Vec *files, Error *error) {
    Str bytes;
    DocsZip zip;
    if (!file_read_all(arena, path, &bytes, error) || !docs_zip_open(arena, bytes, &zip, error)) {
        return false;
    }
    vec_init(files, arena, sizeof(DocsSdlWikiFile));
    for (size_t i = 0; i < zip.entries.count; i++) {
        const DocsZipEntry *entry = vec_at(&zip.entries, i);
        DocsSdlWikiFile file = { 0 };
        if (!split_entry_name(entry->name, &file.folder, &file.name)) {
            continue;
        }
        if (!docs_zip_read(arena, &zip, entry, &file.text, error)) {
            return false;
        }
        file.categories = categories_of(arena, file.text);
        file.kind = kind_of(&file.categories);
        file.has_syntax = syntax_of(file.text, &file.syntax);
        *(DocsSdlWikiFile *)vec_push(files) = file;
    }
    return true;
}

void docs_sdl_wiki_types(DocsTypes *types, Arena *arena, const Vec *files) {
    docs_types_init(types, arena, EXTERNAL_TYPES, sizeof EXTERNAL_TYPES / sizeof EXTERNAL_TYPES[0]);
    for (size_t i = 0; i < files->count; i++) {
        const DocsSdlWikiFile *file = vec_at(files, i);
        if (file->has_syntax && !str_equal(file->kind, STR_LIT("function"))) {
            docs_types_add_code(types, file->syntax);
        }
    }
}

/* ------------------------------------------------------------------ links */

typedef struct {
    Map exact;                  /* "SDL3/SDL_Init" -> its DocsSdlWikiFile */
    Map lower;                  /* "SDL3/sdl_init" -> the first file with that name in any case */
} Wiki;

typedef struct {
    const Wiki *wiki;
    int folder;                 /* the page's own folder, preferred for a bare name */
} LinkContext;

static Str folder_key(Arena *arena, Str folder, Str name) {
    return str_format(arena, "%.*s/%.*s", STR_PRINT(folder), STR_PRINT(name));
}

static Str page_id(Arena *arena, int folder, Str name) {
    return str_format(arena, "%s/%.*s", LIBRARIES[folder], STR_PRINT(name));
}

/* "SDL3/SDL_Init" (folder and page): the page id when that file exists. */
static bool exact_page(Arena *arena, const Wiki *wiki, Str path, Str *id) {
    size_t slash = find_from(path, 0, STR_LIT("/"));
    if (slash == path.length || find_from(path, slash + 1, STR_LIT("/")) != path.length) {
        return false;
    }
    int folder = folder_index(str_slice(path, 0, slash));
    if (folder < 0 || map_get(&wiki->exact, path) == nullptr) {
        return false;
    }
    *id = page_id(arena, folder, str_slice(path, slash + 1, path.length));
    return true;
}

static Str before_hash(Str text) {
    return str_slice(text, 0, find_from(text, 0, STR_LIT("#")));
}

/* A Markdown link as the page model's target: a page of the archive (by full wiki address,
   "Folder/Page", or a bare page name, looked up in the page's folder first), the wiki address
   of a page not in the archive, an outside address as it is, or nothing. */
static Str wiki_link(void *context, Arena *arena, Str href) {
    const LinkContext *link = context;
    const Wiki *wiki = link->wiki;
    Str id;
    static const char *const PREFIXES[] = { WIKI, WIKI_HTTP };
    for (size_t i = 0; i < 2; i++) {
        Str prefix = str_from_cstr(PREFIXES[i]);
        if (!str_starts_with(href, prefix)) {
            continue;
        }
        Str rest = before_hash(str_slice(href, prefix.length, href.length));
        if (exact_page(arena, wiki, rest, &id)) {
            return id;
        }
    }
    if (str_starts_with(href, STR_LIT("http://")) || str_starts_with(href, STR_LIT("https://"))
        || str_starts_with(href, STR_LIT("mailto:"))) {
        return href;
    }
    Str path = before_hash(href);
    while (char_at(path, 0, '/')) {
        path = str_slice(path, 1, path.length);
    }
    while (path.length > 0 && path.data[path.length - 1] == '/') {
        path.length -= 1;
    }
    size_t slash = find_from(path, 0, STR_LIT("/"));
    bool has_two_parts = slash < path.length
        && find_from(path, slash + 1, STR_LIT("/")) == path.length;
    if (has_two_parts && folder_index(str_slice(path, 0, slash)) >= 0) {
        return exact_page(arena, wiki, path, &id) ? id
                                                  : str_format(arena, "%s%.*s", WIKI,
                                                               STR_PRINT(path));
    }
    size_t last = path.length;
    while (last > 0 && path.data[last - 1] != '/') {
        last -= 1;
    }
    Str name = str_lower(arena, str_slice(path, last, path.length));
    for (int k = -1; k < (int)FOLDER_COUNT; k++) {
        int folder = k < 0 ? link->folder : k;
        const DocsSdlWikiFile *file =
            map_get(&wiki->lower, folder_key(arena, str_from_cstr(FOLDERS[folder]), name));
        if (file != nullptr) {
            return page_id(arena, folder, file->name);
        }
    }
    return STR_LIT("");
}

/* ------------------------------------------------------------------ pages */

static void add_span(Vec *spans, Str text, Str link) {
    *(DocsSpan *)vec_push(spans) = (DocsSpan){ text, DOCS_FORMAT_PLAIN, link };
}

/* The page's Markdown without the category footer and the HTML comments, as lines. */
static Vec body_lines(Arena *arena, Str text) {
    size_t after;
    size_t cut = 0;
    while ((cut = footer_rule(text, cut, &after)) < text.length) {
        if (str_starts_with(str_slice(text, after, text.length), STR_LIT("[Category"))) {
            break;
        }
        cut += 1;
    }
    Str body = str_slice(text, 0, cut);
    StrBuilder plain;
    str_builder_init(&plain, arena);
    size_t at = 0;
    while (at < body.length) {
        size_t open = find_from(body, at, STR_LIT("<!--"));
        size_t close = open < body.length ? find_from(body, open + 4, STR_LIT("-->")) : body.length;
        if (close == body.length) {
            str_builder_append(&plain, str_slice(body, at, body.length));
            break;
        }
        str_builder_append(&plain, str_slice(body, at, open));
        at = close + 3;
    }
    Str lines_text = docs_text_replace(arena, str_builder_result(&plain), STR_LIT("\r\n"),
                                       STR_LIT("\n"));
    Vec lines;
    vec_init(&lines, arena, sizeof(Str));
    size_t start = 0;
    for (size_t i = 0; i <= lines_text.length; i++) {
        if (i == lines_text.length || lines_text.data[i] == '\n') {
            *(Str *)vec_push(&lines) = str_slice(lines_text, start, i);
            start = i + 1;
        }
    }
    return lines;
}

static DocsBlock *example_block(Arena *arena, Str c_call, bool has_nasm, Str nasm, Str missing,
                                bool is_official) {
    DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_EXAMPLE);
    DocsExampleVariant *c_variant = vec_push(&block->variants);
    *c_variant = (DocsExampleVariant){ STR_LIT("c"), c_call };
    if (has_nasm) {
        DocsExampleVariant *nasm_variant = vec_push(&block->variants);
        *nasm_variant = (DocsExampleVariant){ STR_LIT("nasm"), nasm };
        block->notes = docs_call_example_sysv_notes(arena, nasm);
    }
    block->is_official = is_official;
    block->missing = missing;
    return block;
}

static bool is_heading_with_id(const DocsBlock *block, Str id) {
    return block->kind == DOCS_BLOCK_HEADING && str_equal(block->id, id);
}

static DocsBlock *block_at(const Vec *blocks, size_t index) {
    return *(DocsBlock **)vec_at(blocks, index);
}

/* The first code block after `from`, or blocks->count. */
static size_t next_code(const Vec *blocks, size_t from) {
    for (size_t k = from; k < blocks->count; k++) {
        if (block_at(blocks, k)->kind == DOCS_BLOCK_CODE) {
            return k;
        }
    }
    return blocks->count;
}

static size_t find_heading(const Vec *blocks, Str id) {
    for (size_t k = 0; k < blocks->count; k++) {
        if (is_heading_with_id(block_at(blocks, k), id)) {
            return k;
        }
    }
    return blocks->count;
}

static void insert_blocks(Arena *arena, Vec *blocks, size_t at, DocsBlock *first,
                          DocsBlock *second) {
    Vec result;
    vec_init(&result, arena, sizeof(DocsBlock *));
    for (size_t k = 0; k <= blocks->count; k++) {
        if (k == at) {
            *(DocsBlock **)vec_push(&result) = first;
            *(DocsBlock **)vec_push(&result) = second;
        }
        if (k < blocks->count) {
            *(DocsBlock **)vec_push(&result) = block_at(blocks, k);
        }
    }
    *blocks = result;
}

/* The C/NASM example: in place of the first code block under "Code Examples" or, without
   one, under a new "Example" heading after the syntax. */
static void add_example(Arena *arena, Vec *blocks, Str syntax, DocsTypes *types) {
    DocsPrototype prototype;
    if (!docs_prototype_parse(arena, syntax, &prototype)) {
        return;
    }
    Str nasm = STR_LIT("");
    Str missing = STR_LIT("");
    bool has_nasm = docs_call_example_sysv(arena, &prototype, types, &nasm, &missing);
    if (prototype.is_inline) {
        missing = STR_LIT("inline");
    }
    size_t examples = find_heading(blocks, STR_LIT("code-examples"));
    if (examples < blocks->count) {
        size_t code = next_code(blocks, examples + 1);
        bool has_heading_between = false;
        for (size_t k = examples + 1; k < code; k++) {
            has_heading_between = has_heading_between
                || block_at(blocks, k)->kind == DOCS_BLOCK_HEADING;
        }
        if (code < blocks->count && !has_heading_between) {
            *(DocsBlock **)vec_at(blocks, code) =
                example_block(arena, block_at(blocks, code)->text, has_nasm, nasm, missing, true);
            return;
        }
    }
    size_t at = blocks->count;
    size_t syntax_heading = find_heading(blocks, STR_LIT("syntax"));
    if (syntax_heading < blocks->count) {
        size_t code = next_code(blocks, syntax_heading + 1);
        at = code < blocks->count ? code + 1 : syntax_heading + 1;
    }
    DocsBlock *heading = docs_block_new(arena, DOCS_BLOCK_HEADING);
    heading->level = 2;
    heading->id = STR_LIT("example");
    add_span(&heading->spans, STR_LIT("Example"), STR_LIT(""));
    Str c_call = docs_call_example_c(arena, &prototype);
    insert_blocks(arena, blocks, at, heading,
                  example_block(arena, c_call, has_nasm, nasm, missing, false));
}

/* The "#define NAME" names of a Syntax block, each at the start of a line. */
static void add_define_keywords(Arena *arena, DocsSourcePage *page, Str syntax) {
    static const char DEFINE[] = "#define";
    size_t line = 0;
    while (line < syntax.length) {
        size_t at = skip_spaces(syntax, line);
        size_t name = skip_spaces(syntax, at + strlen(DEFINE));
        bool is_define = str_starts_with(str_slice(syntax, at, syntax.length), STR_LIT(DEFINE))
                         && name > at + strlen(DEFINE) && name < syntax.length
                         && is_identifier_start(syntax.data[name]);
        if (!is_define) {
            line = next_line(syntax, line);
            continue;
        }
        size_t end = skip_word(syntax, name);
        *(Str *)vec_push(&page->keywords) =
            str_format(arena, "@%.*s", STR_PRINT(str_lower(arena, str_slice(syntax, name, end))));
        line = next_line(syntax, end);
    }
}

static bool is_upper_name_char(char c) {
    return c == '_' || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/* The enumerators of an enum's Syntax block: an upper-case name at the start of a line,
   followed by '=', ',' or the end of the line. */
static void add_enumerator_keywords(Arena *arena, DocsSourcePage *page, Str syntax) {
    Str code = docs_c_strip_comments(arena, syntax);
    size_t open = find_from(code, 0, STR_LIT("{"));
    size_t close = code.length;
    while (close > open + 1 && code.data[close - 1] != '}') {
        close -= 1;
    }
    if (open == code.length || close <= open + 1) {
        return;
    }
    Str inner = str_slice(code, open + 1, close - 1);
    size_t line = 0;
    while (line <= inner.length) {
        size_t name = skip_spaces(inner, line);
        size_t end = name;
        char first = name < inner.length ? inner.data[name] : '\0';
        bool starts_name = first == '_' || (first >= 'A' && first <= 'Z');
        if (starts_name) {
            end = name + 1;
            while (end < inner.length && is_upper_name_char(inner.data[end])) {
                end += 1;
            }
        }
        size_t match_end = 0;
        if (end >= name + 2) {
            size_t after = skip_spaces(inner, end);
            if (after == inner.length) {
                match_end = after;
            } else if (inner.data[after] == '=' || inner.data[after] == ',') {
                match_end = after + 1;
            } else {
                /* "$" before a line end inside the white space */
                for (size_t k = after; k-- > end;) {
                    if (inner.data[k] == '\n') {
                        match_end = k;
                        break;
                    }
                }
            }
        }
        if (match_end == 0) {
            line = next_line(inner, line);
            continue;
        }
        *(Str *)vec_push(&page->keywords) =
            str_format(arena, "@%.*s", STR_PRINT(str_lower(arena, str_slice(inner, name, end))));
        bool ends_at_line_end = match_end < inner.length && inner.data[match_end] == '\n';
        line = ends_at_line_end ? match_end + 1 : next_line(inner, match_end);
    }
}

static DocsSourcePage *convert_file(Arena *arena, const Wiki *wiki, const DocsSdlWikiFile *file,
                                    DocsTypes *types) {
    int folder = folder_index(file->folder);
    LinkContext context = { wiki, folder };
    DocsMarkdownHooks hooks = { &context, wiki_link };
    Vec lines = body_lines(arena, file->text);
    Vec blocks = docs_markdown_blocks(arena, &lines, &hooks);
    Str title = file->name;
    for (size_t k = 0; k < blocks.count; k++) {
        const DocsBlock *block = block_at(&blocks, k);
        if (block->kind == DOCS_BLOCK_HEADING && block->level == 1) {
            Str text = docs_spans_text(arena, &block->spans);
            title = text.length > 0 ? text : file->name;
            break;
        }
    }
    bool is_function = str_equal(file->kind, STR_LIT("function"));
    if (is_function && file->has_syntax) {
        add_example(arena, &blocks, file->syntax, types);
    }

    Str address = str_format(arena, "%s%.*s/%.*s", WIKI, STR_PRINT(file->folder),
                             STR_PRINT(file->name));
    DocsBlock *source = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    add_span(&source->spans, STR_LIT("Source: "), STR_LIT(""));
    add_span(&source->spans, address, address);
    add_span(&source->spans, str_format(arena, " \u00b7 %s", LICENSE_NOTE), STR_LIT(""));
    *(DocsBlock **)vec_push(&blocks) = source;
    if (file->categories.count > 0) {
        DocsBlock *categories = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
        add_span(&categories->spans, STR_LIT("Categories: "), STR_LIT(""));
        for (size_t k = 0; k < file->categories.count; k++) {
            if (k > 0) {
                add_span(&categories->spans, STR_LIT(", "), STR_LIT(""));
            }
            Str category = *(Str *)vec_at(&file->categories, k);
            add_span(&categories->spans, category, wiki_link(&context, arena, category));
        }
        *(DocsBlock **)vec_push(&blocks) = categories;
    }

    Str id = page_id(arena, folder, file->name);
    Str library = str_from_cstr(LIBRARIES[folder]);
    DocsSourcePage *page = docs_source_page_new(arena, id, library, title, file->kind);
    page->blocks = blocks;
    if (is_function && file->has_syntax) {
        Str collapsed = docs_text_replace_spaces(arena, file->syntax, STR_LIT(" "));
        page->signature = docs_text_strip(collapsed);
    }
    Str lower_name = str_lower(arena, file->name);
    *(Str *)vec_push(&page->keywords) = str_format(arena, "!%.*s", STR_PRINT(lower_name));
    *(Str *)vec_push(&page->keywords) = str_format(arena, "~%.*s", STR_PRINT(title));
    bool is_enum = str_equal(file->kind, STR_LIT("enum"));
    if (file->has_syntax && (is_enum || str_equal(file->kind, STR_LIT("datatype"))
                             || str_equal(file->kind, STR_LIT("struct")))) {
        add_define_keywords(arena, page, file->syntax);
        if (is_enum) {
            add_enumerator_keywords(arena, page, file->syntax);
        }
    }
    return page;
}

static int compare_files(const void *a, const void *b) {
    const DocsSdlWikiFile *x = *(const DocsSdlWikiFile *const *)a;
    const DocsSdlWikiFile *y = *(const DocsSdlWikiFile *const *)b;
    Str keys_x[2] = { x->folder, x->name };
    Str keys_y[2] = { y->folder, y->name };
    for (size_t k = 0; k < 2; k++) {
        size_t common = keys_x[k].length < keys_y[k].length ? keys_x[k].length : keys_y[k].length;
        int order = common > 0 ? memcmp(keys_x[k].data, keys_y[k].data, common) : 0;
        if (order != 0) {
            return order;
        }
        if (keys_x[k].length != keys_y[k].length) {
            return keys_x[k].length < keys_y[k].length ? -1 : 1;
        }
    }
    return 0;
}

bool docs_sdl_wiki_import(Arena *arena, Str path, [[maybe_unused]] Str version, Vec *pages,
                          Error *error) {
    Vec files;
    if (!docs_sdl_wiki_read(arena, path, &files, error)) {
        return false;
    }
    Wiki wiki;
    map_init(&wiki.exact, arena);
    map_init(&wiki.lower, arena);
    Vec order;                  /* DocsSdlWikiFile *, sorted */
    vec_init(&order, arena, sizeof(DocsSdlWikiFile *));
    for (size_t i = 0; i < files.count; i++) {
        DocsSdlWikiFile *file = vec_at(&files, i);
        Str key = folder_key(arena, file->folder, file->name);
        if (map_get(&wiki.exact, key) != nullptr) {
            continue;
        }
        map_put(&wiki.exact, key, file);
        Str lower = folder_key(arena, file->folder, str_lower(arena, file->name));
        if (map_get(&wiki.lower, lower) == nullptr) {
            map_put(&wiki.lower, lower, file);
        }
        *(DocsSdlWikiFile **)vec_push(&order) = file;
    }
    DocsTypes types;
    docs_sdl_wiki_types(&types, arena, &files);
    qsort(order.items, order.count, sizeof(DocsSdlWikiFile *), compare_files);
    vec_init(pages, arena, sizeof(DocsSourcePage *));
    for (size_t i = 0; i < order.count; i++) {
        *(DocsSourcePage **)vec_push(pages) =
            convert_file(arena, &wiki, *(DocsSdlWikiFile **)vec_at(&order, i), &types);
    }
    return true;
}
