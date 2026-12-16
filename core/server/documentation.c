/*
 * server/documentation.c — the documentation commands. See documentation.h.
 *
 * Answers are the Python server's (asmdbg/ui/server.py, cmd_docs_*), member by member. The
 * texts of an answer are copied into the request's arena, so a reload of the index never
 * pulls them away before the answer is written.
 */
#include "server/documentation.h"

#include "base/file.h"
#include "base/json.h"
#include "docs/fetch.h"
#include "docs/index.h"
#include "docs/sources.h"
#include "server/protocol.h"

static Str index_path(Arena *arena) {
    return file_join(arena, docs_fetch_folder(arena), STR_LIT("docs.index"));
}

/* The index, loaded or reloaded as needed. Under docs_lock. */
static bool loaded_index(Server *server, Arena *arena, const DocsIndex **index, Error *error) {
    Str path = index_path(arena);
    if (!file_exists(path)) {
        Str old = file_join(arena, docs_fetch_folder(arena), STR_LIT("docs.sqlite"));
        Value *ignored_result;
        Error ignored;
        if (file_exists(old)) {
            (void)bridge_call(&server->bridge, arena, STR_LIT("docs_convert"), nullptr,
                              &ignored_result, &ignored);
        }
    }
    FileStamp stamp;
    if (!file_stamp(path, &stamp)) {
        error_set(error, "%.*s nao existe: rode 'asmdbg docs build'", STR_PRINT(path));
        return false;
    }
    if (server->has_docs && (stamp.write_time != server->docs_stamp.write_time
                             || stamp.size != server->docs_stamp.size)) {
        arena_free(&server->docs_arena);
        server->has_docs = false;
    }
    if (!server->has_docs) {
        arena_init(&server->docs_arena, 64 * 1024 * 1024);
        if (!docs_index_load(&server->docs, &server->docs_arena, path, error)) {
            arena_free(&server->docs_arena);
            return false;
        }
        server->has_docs = true;
        server->docs_stamp = stamp;
    }
    *index = &server->docs;
    return true;
}

static bool has_source(const Value *meta, Str key) {
    const Value *sources = value_object_get(meta, STR_LIT("sources"));
    return sources != nullptr && sources->kind == VALUE_OBJECT && value_object_get(sources, key) != nullptr;
}

bool documentation_status(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                          Value **result, Error *error) {
    Str path = index_path(arena);
    *result = value_new_object(arena);
    mutex_lock(&server->docs_lock);
    const DocsIndex *index;
    bool is_installed = loaded_index(server, arena, &index, error);
    if (!is_installed && file_exists(path)) {
        mutex_unlock(&server->docs_lock);
        return false;   /* there, but unreadable */
    }
    protocol_set_bool(*result, arena, "installed", is_installed);
    protocol_set_string(*result, arena, "path", path);
    if (!is_installed) {
        protocol_set_string(*result, arena, "hint", STR_LIT("rode: asmdbg docs build"));
        mutex_unlock(&server->docs_lock);
        return true;
    }
    Value *libraries = value_new_array(arena);
    Vec counts = docs_index_libraries(index, arena);
    for (size_t i = 0; i < counts.count; i++) {
        const DocsLibrary *library = vec_at(&counts, i);
        Value *item = value_new_object(arena);
        protocol_set_string(item, arena, "library", str_copy(arena, library->library));
        protocol_set_integer(item, arena, "pages", (int64_t)library->pages);
        value_array_push(libraries, item);
    }
    protocol_set(*result, "libraries", libraries);
    protocol_set(*result, "meta", value_copy(arena, index->meta));
    Value *missing = value_new_array(arena);
    for (size_t i = 0; i < DOCS_SOURCE_COUNT; i++) {
        if (!has_source(index->meta, str_from_cstr(DOCS_SOURCES[i].key))) {
            Value *item = value_new_object(arena);
            protocol_set_string(item, arena, "key", str_from_cstr(DOCS_SOURCES[i].key));
            protocol_set_string(item, arena, "title", str_from_cstr(DOCS_SOURCES[i].title));
            value_array_push(missing, item);
        }
    }
    protocol_set(*result, "missing_sources", missing);
    mutex_unlock(&server->docs_lock);
    return true;
}

bool documentation_search(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error) {
    Str query;
    bool has_limit;
    int64_t limit = 50;
    if (!protocol_string(args, "query", &query, error)
        || !protocol_optional_integer(args, "limit", &has_limit, &limit, error)) {
        return false;
    }
    if (!has_limit) {
        limit = 50;
    }
    Str library = protocol_optional_string(args, "library", STR_LIT(""));
    mutex_lock(&server->docs_lock);
    const DocsIndex *index;
    bool is_done = loaded_index(server, arena, &index, error);
    if (is_done) {
        Vec found = docs_index_search(index, arena, query, limit < 0 ? 0 : (size_t)limit, library);
        Value *results = value_new_array(arena);
        for (size_t i = 0; i < found.count; i++) {
            const DocsResult *hit = vec_at(&found, i);
            Value *item = value_new_object(arena);
            protocol_set_string(item, arena, "id", str_copy(arena, hit->id));
            protocol_set_string(item, arena, "anchor", str_copy(arena, hit->anchor));
            protocol_set_string(item, arena, "title", str_copy(arena, hit->title));
            protocol_set_string(item, arena, "section", str_copy(arena, hit->section));
            protocol_set_string(item, arena, "library", str_copy(arena, hit->library));
            protocol_set_string(item, arena, "kind", str_copy(arena, hit->kind));
            protocol_set_string(item, arena, "snippet", hit->snippet);
            value_array_push(results, item);
        }
        *result = value_new_object(arena);
        protocol_set(*result, "results", results);
    }
    mutex_unlock(&server->docs_lock);
    return is_done;
}

bool documentation_page(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error) {
    Str id;
    if (!protocol_string(args, "id", &id, error)) {
        return false;
    }
    mutex_lock(&server->docs_lock);
    const DocsIndex *index;
    bool is_done = loaded_index(server, arena, &index, error);
    if (is_done) {
        const DocsPage *page = docs_index_page(index, id);
        if (page == nullptr) {
            error_set(error, "pagina nao encontrada: %.*s", STR_PRINT(id));
            is_done = false;
        } else {
            is_done = json_parse(arena, str_copy(arena, page->json), result, error);
        }
    }
    mutex_unlock(&server->docs_lock);
    return is_done;
}

bool documentation_lookup(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error) {
    Str word;
    if (!protocol_string(args, "word", &word, error)) {
        return false;
    }
    Str library = protocol_optional_string(args, "library", STR_LIT(""));
    mutex_lock(&server->docs_lock);
    const DocsIndex *index;
    bool is_done = loaded_index(server, arena, &index, error);
    if (is_done) {
        DocsResult found;
        *result = value_new_object(arena);
        if (docs_index_lookup(index, arena, word, library, &found)) {
            Value *hit = value_new_object(arena);
            protocol_set_string(hit, arena, "id", str_copy(arena, found.id));
            protocol_set_string(hit, arena, "anchor", str_copy(arena, found.anchor));
            protocol_set_string(hit, arena, "title", str_copy(arena, found.title));
            protocol_set(*result, "hit", hit);
        } else {
            protocol_set_null(*result, arena, "hit");
        }
    }
    mutex_unlock(&server->docs_lock);
    return is_done;
}

Value *documentation_catalog_rows(Server *server, Arena *arena) {
    static const char *const KINDS[] = { "function", "macro", "datatype", "struct",
                                         "enum", "enumerator", "symbol" };
    mutex_lock(&server->docs_lock);
    const DocsIndex *index;
    Error error;
    Value *rows = nullptr;
    if (loaded_index(server, arena, &index, &error)) {
        rows = value_new_array(arena);
        for (size_t i = 0; i < index->pages.count; i++) {
            const DocsPage *page = vec_at(&index->pages, i);
            bool is_wanted = false;
            for (size_t k = 0; k < sizeof KINDS / sizeof KINDS[0] && !is_wanted; k++) {
                is_wanted = str_equal(page->kind, str_from_cstr(KINDS[k]));
            }
            if (!is_wanted) {
                continue;
            }
            Value *row = value_new_array(arena);
            Str fields[] = { page->library, page->title, page->kind, page->signature };
            for (size_t f = 0; f < 4; f++) {
                value_array_push(row, value_new_string(arena, str_copy(arena, fields[f])));
            }
            value_array_push(rows, row);
        }
    }
    mutex_unlock(&server->docs_lock);
    return rows;
}
