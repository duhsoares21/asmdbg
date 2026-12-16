/*
 * docs/build.c — fetch, convert, write. See build.h.
 */
#include "docs/build.h"

#include <stdlib.h>
#include <string.h>

#include "base/clock.h"
#include "base/file.h"
#include "base/json.h"
#include "base/map.h"
#include "docs/cppreference.h"
#include "docs/msdos.h"
#include "docs/nasm_manual.h"
#include "docs/rbil.h"
#include "docs/sdl_wiki.h"
#include "docs/source_page.h"
#include "docs/win32_docs.h"

static const char INDEX_HEADER[] = "asmdbg docs index 1\n";
static const int INDEX_FORMAT = 1;

/* Weights of the exact terms, as index.py gave them: a term of the page's title, a term of
   one of its headings, a term of an index of the source ('@'), a mention. '!' (the title or
   heading starts with the term) raises the first two. */
static const double WEIGHT_PAGE = 2.6;
static const double WEIGHT_PAGE_LEAD = 3.0;
static const double WEIGHT_ANCHOR = 2.5;
static const double WEIGHT_ANCHOR_LEAD = 2.8;
static const double WEIGHT_INDEX = 2.0;
static const double WEIGHT_BODY = 1.0;
static const double WEIGHT_REPEAT = 0.01;

static const struct {
    const char *key;
    DocsImporter *import;
} IMPORTERS[] = {
    { "nasm", docs_nasm_manual_import }, { "c", docs_cppreference_import },
    { "sdl", docs_sdl_wiki_import },     { "win32", docs_win32_import },
    { "msdos", docs_msdos_import },      { "rbil", docs_rbil_import },
};

/* The page each library of a source starts at, for the home page: label, page. A source not
   listed has one root, labelled with its title and version, at the page named after it. */
static const char *const ROOTS[][3] = {
    { "sdl", "SDL3", "sdl3/FrontPage" },
    { "sdl", "SDL3_ttf", "sdl3_ttf/FrontPage" },
    { "sdl", "SDL3_image", "sdl3_image/FrontPage" },
    { "sdl", "SDL3_mixer", "sdl3_mixer/FrontPage" },
    { "win32", "Win32: windows and buttons", "win32/index" },
    { "msdos", "MS-DOS 2.0: system calls and technical documents", "dos/index" },
    { "rbil", "x86/MS-DOS interrupts (Ralf Brown's Interrupt List)", "dosint/index" },
};

DocsImporter *docs_build_importer(Str key) {
    for (size_t i = 0; i < sizeof IMPORTERS / sizeof IMPORTERS[0]; i++) {
        if (str_equal(key, str_from_cstr(IMPORTERS[i].key))) {
            return IMPORTERS[i].import;
        }
    }
    return nullptr;
}

/* ------------------------------------------------------------------ the about pages */

static Vec one_span(Arena *arena, Str text, DocsFormat format, Str link) {
    Vec spans;
    vec_init(&spans, arena, sizeof(DocsSpan));
    *(DocsSpan *)vec_push(&spans) = (DocsSpan){ text, format, link };
    return spans;
}

static DocsBlock *heading_block(Arena *arena, int level, Str id, Str title) {
    DocsBlock *heading = docs_block_new(arena, DOCS_BLOCK_HEADING);
    heading->level = level;
    heading->id = id;
    heading->spans = one_span(arena, title, DOCS_FORMAT_PLAIN, STR_LIT(""));
    return heading;
}

static DocsBlock *paragraph_block(Arena *arena, Str text, Str link) {
    DocsBlock *paragraph = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    paragraph->spans = one_span(arena, text, DOCS_FORMAT_PLAIN, link);
    return paragraph;
}

/* A row of the licenses table: a label and one span. */
static void add_row(Arena *arena, DocsBlock *table, const char *label, Str text,
                    DocsFormat format, Str link) {
    Vec *row = vec_push(&table->rows);
    vec_init(row, arena, sizeof(Vec));
    *(Vec *)vec_push(row) = one_span(arena, str_from_cstr(label), DOCS_FORMAT_PLAIN, STR_LIT(""));
    *(Vec *)vec_push(row) = one_span(arena, text, format, link);
}

static int compare_strs(const void *a, const void *b) {
    Str x = *(const Str *)a;
    Str y = *(const Str *)b;
    size_t common = x.length < y.length ? x.length : y.length;
    int order = common > 0 ? memcmp(x.data, y.data, common) : 0;
    return order != 0 ? order : (x.length > y.length) - (x.length < y.length);
}

/* The repositories of a file list, sorted, each once. */
static Vec file_bases(Arena *arena, const DocsSource *source) {
    Vec bases;
    vec_init(&bases, arena, sizeof(Str));
    for (size_t i = 0; i < source->file_count; i++) {
        Str base = str_from_cstr(source->files[i].base_url);
        bool is_new = true;
        for (size_t k = 0; k < bases.count && is_new; k++) {
            is_new = !str_equal(*(Str *)vec_at(&bases, k), base);
        }
        if (is_new) {
            *(Str *)vec_push(&bases) = base;
        }
    }
    qsort(bases.items, bases.count, sizeof(Str), compare_strs);
    return bases;
}

static DocsSourcePage *licenses_page(Arena *arena, const Vec *sources) {
    Str title = STR_LIT("Licenses and attribution");
    DocsSourcePage *page = docs_source_page_new(arena, STR_LIT("about/licenses"),
                                                STR_LIT("about"), title, STR_LIT("index"));
    *(DocsBlock **)vec_push(&page->blocks) = heading_block(arena, 1, STR_LIT(""), title);
    *(DocsBlock **)vec_push(&page->blocks) = paragraph_block(
        arena,
        STR_LIT("The documentation below was downloaded from the official sources listed here, "
                "checked against a pinned SHA256 and converted to this viewer's layout. The text "
                "is unchanged and remains under the license of each source."),
        STR_LIT(""));
    for (size_t i = 0; i < sources->count; i++) {
        const DocsSource *source = *(const DocsSource **)vec_at(sources, i);
        Str heading = str_format(arena, "%s %s", source->title, source->version);
        *(DocsBlock **)vec_push(&page->blocks) =
            heading_block(arena, 2, str_from_cstr(source->key), heading);
        DocsBlock *table = docs_block_new(arena, DOCS_BLOCK_TABLE);
        Str license = str_from_cstr(source->license);
        add_row(arena, table, "License", license, DOCS_FORMAT_PLAIN,
                str_from_cstr(source->license_url));
        if (source->file_count > 0) {
            Vec bases = file_bases(arena, source);
            for (size_t k = 0; k < bases.count; k++) {
                Str base = *(Str *)vec_at(&bases, k);
                add_row(arena, table, "Source", base, DOCS_FORMAT_CODE, base);
            }
            add_row(arena, table, "Files",
                    str_format(arena, "%zu files, each pinned by SHA256", source->file_count),
                    DOCS_FORMAT_PLAIN, STR_LIT(""));
        } else {
            Str url = str_from_cstr(source->url);
            add_row(arena, table, "Source", url, DOCS_FORMAT_CODE, url);
            add_row(arena, table, "SHA256", str_from_cstr(source->sha256), DOCS_FORMAT_CODE,
                    STR_LIT(""));
        }
        Str homepage = str_from_cstr(source->homepage);
        add_row(arena, table, "Homepage", homepage, DOCS_FORMAT_PLAIN, homepage);
        *(DocsBlock **)vec_push(&page->blocks) = table;
        *(DocsBlock **)vec_push(&page->blocks) =
            paragraph_block(arena, str_from_cstr(source->attribution), STR_LIT(""));
        if (strcmp(source->key, "nasm") == 0) {
            DocsBlock *full = paragraph_block(arena, STR_LIT("Full license text: "), STR_LIT(""));
            *(DocsSpan *)vec_push(&full->spans) = (DocsSpan){
                STR_LIT("1.1.1 License"), DOCS_FORMAT_PLAIN, STR_LIT("nasm/1.1#section-1.1.1"),
            };
            *(DocsBlock **)vec_push(&page->blocks) = full;
        }
    }
    static const char *const KEYWORDS[] = { "licenses", "license", "attribution" };
    for (size_t i = 0; i < 3; i++) {
        *(Str *)vec_push(&page->keywords) = str_from_cstr(KEYWORDS[i]);
    }
    return page;
}

static void add_link_item(Arena *arena, DocsBlock *list, Str text, Str link) {
    Vec *item = arena_alloc(arena, sizeof(Vec));
    vec_init(item, arena, sizeof(DocsBlock *));
    *(DocsBlock **)vec_push(item) = paragraph_block(arena, text, link);
    *(Vec **)vec_push(&list->items) = item;
}

static DocsSourcePage *home_page(Arena *arena, const Vec *sources) {
    Str title = STR_LIT("Offline documentation");
    DocsSourcePage *page = docs_source_page_new(arena, STR_LIT("about/index"), STR_LIT("about"),
                                                title, STR_LIT("index"));
    *(DocsBlock **)vec_push(&page->blocks) = heading_block(arena, 1, STR_LIT(""), title);
    DocsBlock *list = docs_block_new(arena, DOCS_BLOCK_LIST);
    for (size_t i = 0; i < sources->count; i++) {
        const DocsSource *source = *(const DocsSource **)vec_at(sources, i);
        bool has_roots = false;
        for (size_t k = 0; k < sizeof ROOTS / sizeof ROOTS[0]; k++) {
            if (strcmp(ROOTS[k][0], source->key) == 0) {
                add_link_item(arena, list, str_from_cstr(ROOTS[k][1]), str_from_cstr(ROOTS[k][2]));
                has_roots = true;
            }
        }
        if (!has_roots) {
            Str label = str_format(arena, "%s %s", source->title, source->version);
            add_link_item(arena, list, label, str_from_cstr(source->key));
        }
    }
    add_link_item(arena, list, STR_LIT("Licenses and attribution"), STR_LIT("about/licenses"));
    *(DocsBlock **)vec_push(&page->blocks) = list;
    return page;
}

void docs_build_about_pages(Arena *arena, const Vec *sources, Vec *pages) {
    *(DocsSourcePage **)vec_push(pages) = licenses_page(arena, sources);
    *(DocsSourcePage **)vec_push(pages) = home_page(arena, sources);
}

/* ------------------------------------------------------------------ the index file */

typedef struct {
    Str term;
    Str anchor;
    double weight;
} Term;

/* The exact terms of a page with their weights, in the order they first appear; a term given
   twice keeps the larger weight plus a little for the repetition. Free-text keywords ('~') go
   to `free`. */
static Vec page_terms(Arena *arena, const DocsSourcePage *page, Vec *free) {
    Vec terms;
    vec_init(&terms, arena, sizeof(Term));
    Map places;                 /* term NUL anchor -> size_t * place in terms */
    map_init(&places, arena);
    Str last_part = page->id;
    for (size_t at = page->id.length; at-- > 0;) {
        if (page->id.data[at] == '/') {
            last_part = str_slice(page->id, at + 1, page->id.length);
            break;
        }
    }
    bool is_appendix_section = str_equal(page->kind, STR_LIT("section"))
                               && str_starts_with(last_part, STR_LIT("F."));
    for (size_t i = 0; i < page->keywords.count; i++) {
        Str keyword = *(Str *)vec_at(&page->keywords, i);
        if (str_starts_with(keyword, STR_LIT("~"))) {
            *(Str *)vec_push(free) = str_slice(keyword, 1, keyword.length);
            continue;
        }
        Str prefix;
        Str term;
        Str anchor;
        docs_split_keyword(keyword, &prefix, &term, &anchor);
        bool from_index = memchr(prefix.data, '@', prefix.length) != nullptr;
        bool is_lead = memchr(prefix.data, '!', prefix.length) != nullptr;
        double weight = from_index ? WEIGHT_INDEX : anchor.length > 0 ? WEIGHT_ANCHOR : WEIGHT_PAGE;
        if (is_lead) {
            weight = anchor.length > 0 ? WEIGHT_ANCHOR_LEAD : WEIGHT_PAGE_LEAD;
        }
        if (is_appendix_section && anchor.length == 0) {
            weight = WEIGHT_BODY;
        }
        StrBuilder key_text;    /* term NUL anchor: neither holds a NUL */
        str_builder_init(&key_text, arena);
        str_builder_append(&key_text, term);
        str_builder_append_char(&key_text, '\0');
        str_builder_append(&key_text, anchor);
        Str key = str_builder_result(&key_text);
        size_t *place = map_get(&places, key);
        if (place == nullptr) {
            place = arena_alloc(arena, sizeof(size_t));
            *place = terms.count;
            map_put(&places, key, place);
            *(Term *)vec_push(&terms) = (Term){ term, anchor, weight };
            continue;
        }
        Term *known = vec_at(&terms, *place);
        known->weight = (known->weight > weight ? known->weight : weight) + WEIGHT_REPEAT;
    }
    return terms;
}

/* The words the full-text search reads besides the title and body: every exact term and
   free-text keyword, once each, sorted, joined by spaces. */
static Str keywords_text(Arena *arena, const Vec *terms, const Vec *free) {
    Vec words;
    vec_init(&words, arena, sizeof(Str));
    for (size_t i = 0; i < terms->count; i++) {
        *(Str *)vec_push(&words) = ((Term *)vec_at(terms, i))->term;
    }
    for (size_t i = 0; i < free->count; i++) {
        *(Str *)vec_push(&words) = *(Str *)vec_at(free, i);
    }
    qsort(words.items, words.count, sizeof(Str), compare_strs);
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t i = 0; i < words.count; i++) {
        Str word = *(Str *)vec_at(&words, i);
        if (i > 0 && str_equal(word, *(Str *)vec_at(&words, i - 1))) {
            continue;
        }
        if (text.length > 0 || i > 0) {
            str_builder_append_char(&text, ' ');
        }
        str_builder_append(&text, word);
    }
    return str_builder_result(&text);
}

static void write_field(StrBuilder *out, Str text) {
    str_builder_append_format(out, "%zu:", text.length);
    str_builder_append(out, text);
    str_builder_append_char(out, '\n');
}

static Str compact_json(Arena *arena, const Value *value) {
    StrBuilder json;
    str_builder_init(&json, arena);
    json_write_compact(&json, value);
    return str_builder_result(&json);
}

static Value *meta_value(Arena *arena, const Vec *sources) {
    Value *installed = value_new_object(arena);
    for (size_t i = 0; i < sources->count; i++) {
        const DocsSource *source = *(const DocsSource **)vec_at(sources, i);
        Value *about = value_new_object(arena);
        value_object_set(about, STR_LIT("version"),
                         value_new_string(arena, str_from_cstr(source->version)));
        value_object_set(about, STR_LIT("sha256"),
                         value_new_string(arena, str_from_cstr(source->sha256)));
        value_object_set(about, STR_LIT("license"),
                         value_new_string(arena, str_from_cstr(source->license)));
        value_object_set(installed, str_from_cstr(source->key), about);
    }
    Value *meta = value_new_object(arena);
    value_object_set(meta, STR_LIT("sources"), installed);
    value_object_set(meta, STR_LIT("format"), value_new_integer(arena, INDEX_FORMAT));
    return meta;
}

/* Renames the new index over the old one; a server or an old UI may hold the old file open
   for a moment, so the rename is tried for about three seconds. */
static bool replace_index(Str from, Str to, Error *error) {
    for (int attempt = 0; attempt < 10; attempt++) {
        if (file_replace(from, to, error)) {
            return true;
        }
        clock_sleep(0.3);
    }
    FileProblem problem;
    (void)file_delete(from, &problem);
    error_set(error, "%.*s esta aberto por outro programa (uma UI do asmdbg antiga?): feche-o e "
                     "rode o build de novo", STR_PRINT(to));
    return false;
}

bool docs_build_write_index(Arena *arena, Str path, const Vec *pages, const Vec *sources,
                            Error *error) {
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append(&out, STR_LIT(INDEX_HEADER));
    write_field(&out, compact_json(arena, meta_value(arena, sources)));
    for (size_t i = 0; i < pages->count; i++) {
        const DocsSourcePage *page = *(DocsSourcePage **)vec_at(pages, i);
        Arena scratch;
        arena_init(&scratch, 1 << 20);
        Vec free;
        vec_init(&free, &scratch, sizeof(Str));
        Vec terms = page_terms(&scratch, page, &free);
        Str fields[] = {
            page->id, page->library, page->title, page->kind, page->signature, page->parent,
            keywords_text(&scratch, &terms, &free), docs_blocks_text(&scratch, &page->blocks),
            compact_json(&scratch, docs_source_page_json(&scratch, page)),
            str_format(&scratch, "%zu", terms.count),
        };
        for (size_t f = 0; f < sizeof fields / sizeof fields[0]; f++) {
            write_field(&out, fields[f]);
        }
        for (size_t t = 0; t < terms.count; t++) {
            const Term *term = vec_at(&terms, t);
            write_field(&out, term->term);
            write_field(&out, term->anchor);
            write_field(&out, compact_json(&scratch, value_new_float(&scratch, term->weight)));
        }
        arena_free(&scratch);
    }
    Str folder = file_folder_of(path);
    if (folder.length > 0 && !file_make_folders(folder, error)) {
        return false;
    }
    Str temporary = str_format(arena, "%.*s.tmp", STR_PRINT(path));
    if (!file_write_all(temporary, str_builder_result(&out), error)) {
        return false;
    }
    return replace_index(temporary, path, error);
}

/* ------------------------------------------------------------------ the build */

static void report(DocsProgress *progress, void *context, Str message) {
    if (progress != nullptr) {
        progress(context, message);
    }
}

bool docs_build(Arena *arena, Str folder, const Vec *sources, bool offline,
                DocsProgress *progress, void *context, Str *index_path, size_t *page_count,
                Error *error) {
    Str downloads = file_join(arena, folder, STR_LIT("downloads"));
    Vec pages;
    vec_init(&pages, arena, sizeof(DocsSourcePage *));
    for (size_t i = 0; i < sources->count; i++) {
        const DocsSource *source = *(const DocsSource **)vec_at(sources, i);
        Str path;
        if (!docs_fetch(arena, source, downloads, offline, progress, context, &path, error)) {
            return false;
        }
        report(progress, context,
               str_format(arena, "convertendo %s %s", source->title, source->version));
        DocsImporter *import = docs_build_importer(str_from_cstr(source->key));
        Vec got;
        if (import == nullptr) {
            error_set(error, "fonte sem importador: %s", source->key);
            return false;
        }
        if (!import(arena, path, str_from_cstr(source->version), &got, error)) {
            return false;
        }
        report(progress, context, str_format(arena, "  %zu paginas", got.count));
        for (size_t k = 0; k < got.count; k++) {
            *(DocsSourcePage **)vec_push(&pages) = *(DocsSourcePage **)vec_at(&got, k);
        }
    }
    docs_build_about_pages(arena, sources, &pages);
    *index_path = file_join(arena, folder, STR_LIT("docs.index"));
    if (!docs_build_write_index(arena, *index_path, &pages, sources, error)) {
        return false;
    }
    *page_count = pages.count;
    report(progress, context, str_format(arena, "indice: %.*s (%zu paginas)",
                                         STR_PRINT(*index_path), pages.count));
    return true;
}
