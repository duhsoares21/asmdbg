/*
 * docs/index.c — reading docs.index and searching it. See index.h.
 *
 * The exact-term part reproduces the SQL of index.py: rows grouped by page and anchor,
 * ordered by the shortest term, then the summed weight (highest first), then the page id.
 * Groups that tie on all three (one page, two anchors) keep the order of their anchors.
 */
#include "docs/index.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/json.h"

static const char HEADER[] = "asmdbg docs index 1\n";

/* ------------------------------------------------------------------ reading the file */

typedef struct {
    Str bytes;
    size_t at;
    bool is_broken;
} FieldReader;

static Str read_field(FieldReader *reader) {
    size_t length = 0;
    size_t at = reader->at;
    while (at < reader->bytes.length && reader->bytes.data[at] >= '0' && reader->bytes.data[at] <= '9') {
        length = length * 10 + (size_t)(reader->bytes.data[at] - '0');
        at += 1;
    }
    if (reader->is_broken || at == reader->at || at >= reader->bytes.length
        || reader->bytes.data[at] != ':' || reader->bytes.length - at - 1 < length + 1
        || reader->bytes.data[at + 1 + length] != '\n') {
        reader->is_broken = true;
        return (Str){ 0 };
    }
    reader->at = at + 1 + length + 1;
    return str_slice(reader->bytes, at + 1, at + 1 + length);
}

static size_t read_count(FieldReader *reader) {
    Str text = read_field(reader);
    size_t count = 0;
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] < '0' || text.data[i] > '9') {
            reader->is_broken = true;
            return 0;
        }
        count = count * 10 + (size_t)(text.data[i] - '0');
    }
    return count;
}

static double read_weight(FieldReader *reader) {
    Str text = read_field(reader);
    char number[64];
    if (text.length == 0 || text.length >= sizeof number) {
        reader->is_broken = true;
        return 0.0;
    }
    memcpy(number, text.data, text.length);
    number[text.length] = '\0';
    char *end;
    double weight = strtod(number, &end);
    reader->is_broken = reader->is_broken || *end != '\0';
    return weight;
}

static void read_page(FieldReader *reader, DocsIndex *index) {
    DocsPage page;
    Str *fields[] = { &page.id, &page.library, &page.title, &page.kind, &page.signature,
                      &page.parent, &page.keywords, &page.body, &page.json };
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) {
        *fields[i] = read_field(reader);
    }
    size_t term_count = read_count(reader);
    for (size_t i = 0; i < term_count && !reader->is_broken; i++) {
        DocsTerm *term = vec_push(&index->terms);
        term->term = read_field(reader);
        term->anchor = read_field(reader);
        term->weight = read_weight(reader);
        term->page = (uint32_t)index->pages.count;
    }
    *(DocsPage *)vec_push(&index->pages) = page;
}

bool docs_index_load(DocsIndex *index, Arena *arena, Str path, Error *error) {
    Str bytes;
    if (!file_read_all(arena, path, &bytes, error)) {
        return false;
    }
    *index = (DocsIndex){ 0 };
    vec_init(&index->pages, arena, sizeof(DocsPage));
    vec_init(&index->terms, arena, sizeof(DocsTerm));
    FieldReader reader = { bytes, STR_LIT(HEADER).length, !str_starts_with(bytes, STR_LIT(HEADER)) };
    Str meta = read_field(&reader);
    while (!reader.is_broken && reader.at < bytes.length) {
        read_page(&reader, index);
    }
    Error json_error;
    if (reader.is_broken || !json_parse(arena, meta, &index->meta, &json_error)
        || index->meta->kind != VALUE_OBJECT) {
        error_set(error, "%.*s esta danificado: rode 'asmdbg docs build'", STR_PRINT(path));
        return false;
    }

    map_init(&index->pages_by_id, arena);
    DocsPage *pages = index->pages.items;
    Str *columns = arena_alloc(arena, (index->pages.count + 1) * DOCS_COLUMN_COUNT * sizeof(Str));
    for (size_t i = 0; i < index->pages.count; i++) {
        map_put(&index->pages_by_id, pages[i].id, &pages[i]);
        columns[i * DOCS_COLUMN_COUNT + DOCS_COLUMN_TITLE] = pages[i].title;
        columns[i * DOCS_COLUMN_COUNT + DOCS_COLUMN_KEYWORDS] = pages[i].keywords;
        columns[i * DOCS_COLUMN_COUNT + DOCS_COLUMN_BODY] = pages[i].body;
    }
    docs_fulltext_build(&index->fulltext, arena, columns, index->pages.count);
    return true;
}

const DocsPage *docs_index_page(const DocsIndex *index, Str id) {
    return map_get(&index->pages_by_id, id);
}

/* ------------------------------------------------------------------ filters */

static char ascii_lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

/* SQLite's `text LIKE 'prefix%'`: ASCII letters match in either case. */
static bool like_prefix(Str text, Str prefix) {
    if (text.length < prefix.length) {
        return false;
    }
    for (size_t i = 0; i < prefix.length; i++) {
        if (ascii_lower(text.data[i]) != ascii_lower(prefix.data[i])) {
            return false;
        }
    }
    return true;
}

typedef struct {
    Str name;
    bool is_prefix;
} LibraryItem;

/* "nasm" | "c,sdl3*" -> the items; none means every library. */
static Vec library_items(Arena *arena, Str spec) {
    Vec items;
    vec_init(&items, arena, sizeof(LibraryItem));
    size_t begin = 0;
    for (size_t at = 0; at <= spec.length; at++) {
        if (at < spec.length && spec.data[at] != ',') {
            continue;
        }
        Str item = str_trim(str_slice(spec, begin, at));
        begin = at + 1;
        if (item.length > 0) {
            bool is_prefix = str_ends_with(item, STR_LIT("*"));
            *(LibraryItem *)vec_push(&items) = (LibraryItem){
                is_prefix ? str_slice(item, 0, item.length - 1) : item, is_prefix,
            };
        }
    }
    return items;
}

static bool library_accepts(const Vec *items, Str library) {
    if (items->count == 0) {
        return true;
    }
    for (size_t i = 0; i < items->count; i++) {
        const LibraryItem *item = vec_at(items, i);
        if (item->is_prefix ? like_prefix(library, item->name) : str_equal(library, item->name)) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ exact terms */

typedef struct {
    uint32_t page;
    Str page_id;
    Str anchor;
    double weight;
    size_t shortest;
} TermGroup;

static int compare_str(Str a, Str b) {
    int order = memcmp(a.data, b.data, a.length < b.length ? a.length : b.length);
    return order != 0 ? order : (a.length > b.length) - (a.length < b.length);
}

static int compare_groups_by_weight(const void *a, const void *b) {
    const TermGroup *x = a;
    const TermGroup *y = b;
    if (x->weight != y->weight) {
        return x->weight > y->weight ? -1 : 1;
    }
    int order = compare_str(x->page_id, y->page_id);
    return order != 0 ? order : compare_str(x->anchor, y->anchor);
}

static int compare_groups_by_length(const void *a, const void *b) {
    const TermGroup *x = a;
    const TermGroup *y = b;
    if (x->shortest != y->shortest) {
        return x->shortest < y->shortest ? -1 : 1;
    }
    return compare_groups_by_weight(a, b);
}

/* The terms equal to `word` (or starting with it), grouped by page and anchor, in order. */
static Vec term_groups(const DocsIndex *index, Arena *arena, Str word, bool is_prefix,
                       const Vec *libraries, bool by_length) {
    Vec groups;
    vec_init(&groups, arena, sizeof(TermGroup));
    Map by_key;
    map_init(&by_key, arena);
    const DocsPage *pages = index->pages.items;
    const DocsTerm *terms = index->terms.items;
    for (size_t i = 0; i < index->terms.count; i++) {
        const DocsTerm *term = &terms[i];
        bool is_match = is_prefix ? like_prefix(term->term, word) : str_equal(term->term, word);
        if (!is_match || !library_accepts(libraries, pages[term->page].library)) {
            continue;
        }
        Str key = str_format(arena, "%u\x1f%.*s", term->page, STR_PRINT(term->anchor));
        size_t *place = map_get(&by_key, key);
        if (place == nullptr) {
            place = arena_alloc(arena, sizeof *place);
            *place = groups.count;
            map_put(&by_key, key, place);
            *(TermGroup *)vec_push(&groups) = (TermGroup){
                term->page, pages[term->page].id, term->anchor, 0.0, term->term.length,
            };
        }
        TermGroup *group = vec_at(&groups, *place);
        group->weight += term->weight;
        if (term->term.length < group->shortest) {
            group->shortest = term->term.length;
        }
    }
    qsort(groups.items, groups.count, sizeof(TermGroup),
          by_length ? compare_groups_by_length : compare_groups_by_weight);
    return groups;
}

/* ------------------------------------------------------------------ search */

/* The text of the heading `anchor` of the page (its spans joined). */
static Str anchor_title(Arena *arena, const DocsPage *page, Str anchor) {
    Value *json;
    Error error;
    if (!json_parse(arena, page->json, &json, &error) || json->kind != VALUE_OBJECT) {
        return STR_LIT("");
    }
    const Value *blocks = value_object_get(json, STR_LIT("blocks"));
    for (size_t i = 0; blocks != nullptr && blocks->kind == VALUE_ARRAY && i < blocks->items.count; i++) {
        const Value *block = value_array_at(blocks, i);
        const Value *type = value_object_get(block, STR_LIT("t"));
        const Value *id = value_object_get(block, STR_LIT("id"));
        const Value *spans = value_object_get(block, STR_LIT("spans"));
        if (type == nullptr || type->kind != VALUE_STRING || !str_equal(type->string, STR_LIT("h"))
            || id == nullptr || id->kind != VALUE_STRING || !str_equal(id->string, anchor)
            || spans == nullptr || spans->kind != VALUE_ARRAY) {
            continue;
        }
        StrBuilder text;
        str_builder_init(&text, arena);
        for (size_t k = 0; k < spans->items.count; k++) {
            const Value *piece = value_object_get(value_array_at(spans, k), STR_LIT("x"));
            if (piece != nullptr && piece->kind == VALUE_STRING) {
                str_builder_append(&text, piece->string);
            }
        }
        return str_builder_result(&text);
    }
    return STR_LIT("");
}

typedef struct {
    const DocsIndex *index;
    Arena *arena;
    size_t limit;
    Vec results;                /* DocsResult */
    Map seen;                   /* "page\x1fanchor" */
} SearchResults;

static void add_result(SearchResults *search, uint32_t page_number, Str anchor, Str snippet) {
    const DocsPage *page = vec_at(&search->index->pages, page_number);
    Str key = str_format(search->arena, "%.*s\x1f%.*s", STR_PRINT(page->id), STR_PRINT(anchor));
    if (search->results.count >= search->limit || map_get(&search->seen, key) != nullptr) {
        return;
    }
    map_put(&search->seen, key, search);
    *(DocsResult *)vec_push(&search->results) = (DocsResult){
        .id = page->id,
        .anchor = anchor,
        .title = page->title,
        .section = anchor.length > 0 ? anchor_title(search->arena, page, anchor) : STR_LIT(""),
        .library = page->library,
        .kind = page->kind,
        .snippet = snippet,
    };
}

/* Python's str.strip() for the white space a search box can hold. */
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

Vec docs_index_search(const DocsIndex *index, Arena *arena, Str query, size_t limit,
                      Str library) {
    SearchResults search = { .index = index, .arena = arena, .limit = limit };
    vec_init(&search.results, arena, sizeof(DocsResult));
    map_init(&search.seen, arena);
    Str text = strip(query);
    if (text.length == 0) {
        return search.results;
    }
    Vec libraries = library_items(arena, library);
    Str lower = str_lower(arena, text);
    for (int pass = 0; pass < 2; pass++) {
        Vec groups = term_groups(index, arena, lower, pass == 1, &libraries, true);
        for (size_t i = 0; i < groups.count && i < limit * 2; i++) {
            const TermGroup *group = vec_at(&groups, i);
            add_result(&search, group->page, group->anchor, STR_LIT(""));
        }
    }
    if (search.results.count >= limit) {
        return search.results;
    }
    DocsMatch match;
    docs_fulltext_match(&index->fulltext, arena, text, &match);
    size_t taken = 0;
    for (size_t i = 0; i < match.hits.count && taken < limit; i++) {
        const DocsHit *hit = vec_at(&match.hits, i);
        const DocsPage *page = vec_at(&index->pages, hit->row);
        if (!library_accepts(&libraries, page->library)) {
            continue;
        }
        taken += 1;
        add_result(&search, hit->row, STR_LIT(""),
                   docs_fulltext_snippet(&index->fulltext, arena, &match, hit->row, page->body));
    }
    return search.results;
}

bool docs_index_lookup(const DocsIndex *index, Arena *arena, Str word, Str library,
                       DocsResult *hit) {
    Str lower = str_lower(arena, strip(word));
    if (lower.length == 0) {
        return false;
    }
    Vec libraries = library_items(arena, library);
    Vec groups = term_groups(index, arena, lower, false, &libraries, false);
    if (groups.count == 0) {
        return false;
    }
    const TermGroup *best = groups.items;
    const DocsPage *page = vec_at(&index->pages, best->page);
    *hit = (DocsResult){ .id = page->id, .anchor = best->anchor, .title = page->title };
    return true;
}

/* ------------------------------------------------------------------ libraries */

static int compare_libraries(const void *a, const void *b) {
    return compare_str(((const DocsLibrary *)a)->library, ((const DocsLibrary *)b)->library);
}

Vec docs_index_libraries(const DocsIndex *index, Arena *arena) {
    Vec libraries;
    vec_init(&libraries, arena, sizeof(DocsLibrary));
    Map by_name;
    map_init(&by_name, arena);
    for (size_t i = 0; i < index->pages.count; i++) {
        const DocsPage *page = vec_at(&index->pages, i);
        size_t *place = map_get(&by_name, page->library);
        if (place == nullptr) {
            place = arena_alloc(arena, sizeof *place);
            *place = libraries.count;
            map_put(&by_name, page->library, place);
            *(DocsLibrary *)vec_push(&libraries) = (DocsLibrary){ page->library, 0 };
        }
        ((DocsLibrary *)vec_at(&libraries, *place))->pages += 1;
    }
    qsort(libraries.items, libraries.count, sizeof(DocsLibrary), compare_libraries);
    return libraries;
}
