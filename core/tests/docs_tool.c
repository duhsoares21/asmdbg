/*
 * tests/docs_tool.c — prints what the C documentation code sees, for tests/test_core_docs.py
 * to compare with the Python version (zipfile, zlib, hashlib, asmdbg/docs/sources.py).
 *
 *     docs_tool sources                       the pinned table, one field per line
 *     docs_tool zip ARCHIVE                   name, size and SHA-256 of every entry
 *     docs_tool inflate RAW SIZE              SHA-256 of a raw DEFLATE stream decoded
 *     docs_tool sha256 FILE
 *     docs_tool fetch FOLDER NAME URL SHA256 [--offline]
 *                                             docs_fetch of a one-archive source
 *     docs_tool query INDEX                   loads docs.index, then answers one request per
 *                                             line of standard input with one JSON line:
 *                                               search TAB LIMIT TAB LIBRARY TAB QUERY
 *                                               lookup TAB LIBRARY TAB WORD
 *                                               page TAB ID
 *                                               libraries
 *                                             (as asmdbg/docs/index.py's DocsIndex returns them)
 *     docs_tool unescape FILE                 FILE has one JSON string per line; prints each
 *                                             through docs_html_unescape, as a JSON string
 *     docs_tool tokens FILE                   the HTML tokens of FILE, one JSON array per line:
 *                                             [KIND, TEXT, [[NAME, VALUE]...]], KIND one of
 *                                             "start", "end", "empty", "text"
 *     docs_tool blocks FILE                   the blocks of FILE (docs_html_blocks, no hooks), JSON
 *     docs_tool import nasm|c ARCHIVE VERSION one JSON line per page: {"page", "keywords",
 *                                             "anchors", "body"}
 *
 * Failures print "error: MESSAGE" on standard output, so the test can compare them too.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/arena.h"
#include "base/file.h"
#include "base/json.h"
#include "base/sha256.h"
#include "docs/cppreference.h"
#include "docs/fetch.h"
#include "docs/html.h"
#include "docs/html_blocks.h"
#include "docs/index.h"
#include "docs/inflate.h"
#include "docs/nasm_manual.h"
#include "docs/source_page.h"
#include "docs/sources.h"
#include "docs/zip.h"

static int fail(const Error *error) {
    printf("error: %s\n", error->message);
    return 0;
}

static Str sha256_of(Arena *arena, Str bytes) {
    Sha256 sha;
    Error error;
    if (!sha256_begin(&sha, &error)) {
        return STR_LIT("");
    }
    sha256_update(&sha, bytes.data, bytes.length);
    return sha256_finish(&sha, arena);
}

static void print_sources(void) {
    for (size_t i = 0; i < DOCS_SOURCE_COUNT; i++) {
        const DocsSource *s = &DOCS_SOURCES[i];
        const char *fields[][2] = {
            { "key", s->key }, { "title", s->title }, { "version", s->version },
            { "url", s->url }, { "sha256", s->sha256 }, { "filename", s->filename },
            { "license", s->license }, { "license_url", s->license_url },
            { "homepage", s->homepage }, { "attribution", s->attribution },
        };
        for (size_t f = 0; f < sizeof fields / sizeof fields[0]; f++) {
            printf("%s\t%s\t%s\n", s->key, fields[f][0], fields[f][1]);
        }
        for (size_t f = 0; f < s->file_count; f++) {
            printf("%s\tfile\t%s\t%s\t%s\n", s->key, s->files[f].base_url, s->files[f].path,
                   s->files[f].sha256);
        }
    }
}

static int list_zip(Arena *arena, Str path) {
    Str bytes;
    DocsZip zip;
    Error error;
    if (!file_read_all(arena, path, &bytes, &error) || !docs_zip_open(arena, bytes, &zip, &error)) {
        return fail(&error);
    }
    for (size_t i = 0; i < zip.entries.count; i++) {
        const DocsZipEntry *entry = vec_at(&zip.entries, i);
        Str contents;
        if (!docs_zip_read(arena, &zip, entry, &contents, &error)) {
            return fail(&error);
        }
        printf("%.*s\t%zu\t%.*s\n", STR_PRINT(entry->name), contents.length,
               STR_PRINT(sha256_of(arena, contents)));
    }
    return 0;
}

static int inflate_file(Arena *arena, Str path, size_t size) {
    Str compressed;
    Error error;
    if (!file_read_all(arena, path, &compressed, &error)) {
        return fail(&error);
    }
    uint8_t *output = arena_alloc(arena, size);
    if (!docs_inflate(compressed, output, size, &error)) {
        return fail(&error);
    }
    printf("%.*s\n", STR_PRINT(sha256_of(arena, (Str){ (const char *)output, size })));
    return 0;
}

static void print_progress([[maybe_unused]] void *context, Str message) {
    printf("progress: %.*s\n", STR_PRINT(message));
}

static int fetch(Arena *arena, char **argv, bool offline) {
    DocsSource source = {
        .key = "x", .filename = argv[3], .url = argv[4], .sha256 = argv[5],
    };
    Str path;
    Error error;
    if (!docs_fetch(arena, &source, str_from_cstr(argv[2]), offline, print_progress, nullptr,
                    &path, &error)) {
        return fail(&error);
    }
    printf("ok: %.*s\n", STR_PRINT(path));
    return 0;
}

static Value *string_value(Arena *arena, Str text) {
    return value_new_string(arena, text);
}

static Value *result_value(Arena *arena, const DocsResult *hit, bool is_lookup) {
    Value *item = value_new_object(arena);
    value_object_set(item, STR_LIT("id"), string_value(arena, hit->id));
    value_object_set(item, STR_LIT("anchor"), string_value(arena, hit->anchor));
    value_object_set(item, STR_LIT("title"), string_value(arena, hit->title));
    if (!is_lookup) {
        value_object_set(item, STR_LIT("section"), string_value(arena, hit->section));
        value_object_set(item, STR_LIT("library"), string_value(arena, hit->library));
        value_object_set(item, STR_LIT("kind"), string_value(arena, hit->kind));
        value_object_set(item, STR_LIT("snippet"), string_value(arena, hit->snippet));
    }
    return item;
}

/* The tab-separated fields of a request line. */
static Vec split_tabs(Arena *arena, Str line) {
    Vec fields;
    vec_init(&fields, arena, sizeof(Str));
    size_t begin = 0;
    for (size_t at = 0; at <= line.length; at++) {
        if (at == line.length || line.data[at] == '\t') {
            *(Str *)vec_push(&fields) = str_slice(line, begin, at);
            begin = at + 1;
        }
    }
    return fields;
}

static Value *answer(const DocsIndex *index, Arena *arena, Str line) {
    Vec fields = split_tabs(arena, line);
    Str *field = fields.items;
    if (fields.count == 4 && str_equal(field[0], STR_LIT("search"))) {
        Vec found = docs_index_search(index, arena, field[3],
                                      strtoull(str_to_cstr(arena, field[1]), nullptr, 10), field[2]);
        Value *results = value_new_array(arena);
        for (size_t i = 0; i < found.count; i++) {
            value_array_push(results, result_value(arena, vec_at(&found, i), false));
        }
        return results;
    }
    if (fields.count == 3 && str_equal(field[0], STR_LIT("lookup"))) {
        DocsResult hit;
        return docs_index_lookup(index, arena, field[2], field[1], &hit)
                   ? result_value(arena, &hit, true)
                   : value_new_null(arena);
    }
    if (fields.count == 2 && str_equal(field[0], STR_LIT("page"))) {
        const DocsPage *page = docs_index_page(index, field[1]);
        Value *json;
        Error error;
        return page != nullptr && json_parse(arena, page->json, &json, &error) ? json
                                                                               : value_new_null(arena);
    }
    Value *libraries = value_new_array(arena);
    Vec counts = docs_index_libraries(index, arena);
    for (size_t i = 0; i < counts.count; i++) {
        const DocsLibrary *library = vec_at(&counts, i);
        Value *item = value_new_object(arena);
        value_object_set(item, STR_LIT("library"), string_value(arena, library->library));
        value_object_set(item, STR_LIT("pages"), value_new_integer(arena, (int64_t)library->pages));
        value_array_push(libraries, item);
    }
    return libraries;
}

static int query(Arena *arena, Str path) {
    DocsIndex index;
    Error error;
    if (!docs_index_load(&index, arena, path, &error)) {
        return fail(&error);
    }
    char line[4096];
    while (fgets(line, sizeof line, stdin) != nullptr) {
        Str text = str_from_cstr(line);
        while (text.length > 0 && (text.data[text.length - 1] == '\n' || text.data[text.length - 1] == '\r')) {
            text.length -= 1;
        }
        Arena request;
        arena_init(&request, 1 << 20);
        StrBuilder output;
        str_builder_init(&output, &request);
        json_write(&output, answer(&index, &request, text), 0);
        Str json = str_builder_result(&output);
        printf("%.*s\n", STR_PRINT(json));
        fflush(stdout);
        arena_free(&request);
    }
    return 0;
}

static void print_value(Arena *arena, const Value *value) {
    StrBuilder output;
    str_builder_init(&output, arena);
    json_write(&output, value, 0);
    Str json = str_builder_result(&output);
    printf("%.*s\n", STR_PRINT(json));
}

static int unescape_lines(Arena *arena, Str path) {
    Str text;
    Error error;
    if (!file_read_all(arena, path, &text, &error)) {
        return fail(&error);
    }
    size_t begin = 0;
    for (size_t at = 0; at < text.length; at++) {
        if (text.data[at] != '\n') {
            continue;
        }
        Value *line;
        if (!json_parse(arena, str_slice(text, begin, at), &line, &error)) {
            return fail(&error);
        }
        print_value(arena, value_new_string(arena, docs_html_unescape(arena, line->string)));
        begin = at + 1;
    }
    return 0;
}

static int print_tokens(Arena *arena, Str path) {
    Str html;
    Error error;
    if (!file_read_all(arena, path, &html, &error)) {
        return fail(&error);
    }
    static const char *const KINDS[] = { "start", "end", "empty", "text" };
    Vec tokens = docs_html_tokens(arena, html);
    for (size_t i = 0; i < tokens.count; i++) {
        const DocsHtmlToken *token = vec_at(&tokens, i);
        Value *item = value_new_array(arena);
        value_array_push(item, value_new_string(arena, str_from_cstr(KINDS[token->kind])));
        value_array_push(item, value_new_string(arena, token->text));
        Value *attributes = value_new_array(arena);
        for (size_t k = 0; token->kind != DOCS_HTML_TEXT && k < token->attributes.count; k++) {
            const DocsHtmlAttribute *attribute = vec_at(&token->attributes, k);
            Value *pair = value_new_array(arena);
            value_array_push(pair, value_new_string(arena, attribute->name));
            value_array_push(pair, value_new_string(arena, attribute->value));
            value_array_push(attributes, pair);
        }
        value_array_push(item, attributes);
        print_value(arena, item);
    }
    return 0;
}

static int print_blocks(Arena *arena, Str path) {
    Str html;
    Error error;
    if (!file_read_all(arena, path, &html, &error)) {
        return fail(&error);
    }
    Vec blocks = docs_html_blocks(arena, html, nullptr);
    print_value(arena, docs_blocks_json(arena, &blocks));
    return 0;
}

static int import_pages(Arena *arena, const char *source, Str path, Str version) {
    Vec pages;
    Error error;
    bool ok = strcmp(source, "nasm") == 0
                  ? docs_nasm_manual_import(arena, path, version, &pages, &error)
                  : docs_cppreference_import(arena, path, version, &pages, &error);
    if (!ok) {
        return fail(&error);
    }
    for (size_t i = 0; i < pages.count; i++) {
        const DocsSourcePage *page = *(DocsSourcePage **)vec_at(&pages, i);
        Value *item = value_new_object(arena);
        value_object_set(item, STR_LIT("page"), docs_source_page_json(arena, page));
        Value *keywords = value_new_array(arena);
        for (size_t k = 0; k < page->keywords.count; k++) {
            value_array_push(keywords, value_new_string(arena, *(Str *)vec_at(&page->keywords, k)));
        }
        value_object_set(item, STR_LIT("keywords"), keywords);
        Value *anchors = value_new_object(arena);
        for (size_t k = 0; k < page->anchors.entries.count; k++) {
            const MapEntry *entry = vec_at(&page->anchors.entries, k);
            value_object_set(anchors, entry->key, value_new_string(arena, *(Str *)entry->value));
        }
        value_object_set(item, STR_LIT("anchors"), anchors);
        Str body = docs_blocks_text(arena, &page->blocks);
        value_object_set(item, STR_LIT("body"), value_new_string(arena, body));
        print_value(arena, item);
    }
    return 0;
}

int main(int argc, char **argv) {
    Arena arena;
    arena_init(&arena, 1 << 20);
    int status = 2;
    if (argc == 2 && strcmp(argv[1], "sources") == 0) {
        print_sources();
        status = 0;
    } else if (argc == 3 && strcmp(argv[1], "zip") == 0) {
        status = list_zip(&arena, str_from_cstr(argv[2]));
    } else if (argc == 4 && strcmp(argv[1], "inflate") == 0) {
        status = inflate_file(&arena, str_from_cstr(argv[2]), strtoull(argv[3], nullptr, 10));
    } else if (argc == 3 && strcmp(argv[1], "sha256") == 0) {
        Str hex;
        Error error;
        status = sha256_file(&arena, str_from_cstr(argv[2]), &hex, &error)
                 ? printf("%.*s\n", STR_PRINT(hex)), 0
                 : fail(&error);
    } else if ((argc == 6 || (argc == 7 && strcmp(argv[6], "--offline") == 0))
               && strcmp(argv[1], "fetch") == 0) {
        status = fetch(&arena, argv, argc == 7);
    } else if (argc == 3 && strcmp(argv[1], "query") == 0) {
        status = query(&arena, str_from_cstr(argv[2]));
    } else if (argc == 3 && strcmp(argv[1], "unescape") == 0) {
        status = unescape_lines(&arena, str_from_cstr(argv[2]));
    } else if (argc == 3 && strcmp(argv[1], "tokens") == 0) {
        status = print_tokens(&arena, str_from_cstr(argv[2]));
    } else if (argc == 3 && strcmp(argv[1], "blocks") == 0) {
        status = print_blocks(&arena, str_from_cstr(argv[2]));
    } else if (argc == 5 && strcmp(argv[1], "import") == 0
               && (strcmp(argv[2], "nasm") == 0 || strcmp(argv[2], "c") == 0)) {
        status = import_pages(&arena, argv[2], str_from_cstr(argv[3]), str_from_cstr(argv[4]));
    } else {
        fprintf(stderr, "usage: see the comment at the top of docs_tool.c\n");
    }
    arena_free(&arena);
    return status;
}
