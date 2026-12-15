/*
 * analysis/suppress.c — matching findings against the [suppress] entries.
 */
#include "analysis/suppress.h"

#include <stdlib.h>
#include <string.h>

#include "base/glob.h"

/* The position of the last ':' of `key`, or false when it has none. */
static bool split_key(Str key, size_t *colon) {
    for (size_t i = key.length; i > 0; i--) {
        if (key.data[i - 1] == ':') {
            *colon = i - 1;
            return true;
        }
    }
    return false;
}

static int compare_ids(const void *left, const void *right) {
    const Str *a = left;
    const Str *b = right;
    size_t length = a->length < b->length ? a->length : b->length;
    int difference = memcmp(a->data, b->data, length);
    return difference != 0 ? difference : (a->length > b->length) - (a->length < b->length);
}

/* "['X', 'Y']": the unknown IDs, sorted and written as Python writes a list. */
static Str unknown_ids(Arena *arena, Str ids) {
    Vec all = project_split_ids(arena, ids);
    Vec unknown;
    vec_init(&unknown, arena, sizeof(Str));
    for (size_t i = 0; i < all.count; i++) {
        Str id = *(Str *)vec_at(&all, i);
        bool repeated = false;
        for (size_t k = 0; k < unknown.count && !repeated; k++) {
            repeated = str_equal(*(Str *)vec_at(&unknown, k), id);
        }
        if (catalog_find(id) == nullptr && !repeated) {
            *(Str *)vec_push(&unknown) = id;
        }
    }
    if (unknown.count == 0) {
        return (Str){ 0 };
    }
    qsort(unknown.items, unknown.count, sizeof(Str), compare_ids);
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append_char(&text, '[');
    for (size_t i = 0; i < unknown.count; i++) {
        str_builder_append_format(&text, "%s'%.*s'", i > 0 ? ", " : "",
                                  STR_PRINT(*(Str *)vec_at(&unknown, i)));
    }
    str_builder_append_char(&text, ']');
    return str_builder_result(&text);
}

bool suppress_validate(const Project *project, Error *error) {
    Arena scratch;
    arena_init(&scratch, 1024);
    bool ok = true;
    for (size_t i = 0; i < project->suppress.count && ok; i++) {
        const ProjectSuppression *entry = vec_at(&project->suppress, i);
        size_t colon;
        Str unknown = unknown_ids(&scratch, entry->ids);
        if (!split_key(entry->key, &colon)) {
            error_set(error, "[suppress] chave invalida '%.*s': use \"arquivo:alvo\"",
                      STR_PRINT(entry->key));
            ok = false;
        } else if (unknown.length > 0) {
            error_set(error, "[suppress] '%.*s': ID desconhecido %.*s", STR_PRINT(entry->key),
                      STR_PRINT(unknown));
            ok = false;
        }
    }
    arena_free(&scratch);
    return ok;
}

/* Whether `target` is one of the comma-separated parts of `subject`. */
static bool names_subject(Str target, Str subject) {
    size_t start = 0;
    for (size_t at = 0; at <= subject.length; at++) {
        if (at == subject.length || subject.data[at] == ',') {
            if (str_equal(target, str_slice(subject, start, at))) {
                return true;
            }
            start = at + 1;
        }
    }
    return false;
}

static bool target_matches(Arena *arena, Str target, const Finding *finding) {
    return str_equal(target, STR_LIT("*"))
           || str_equal(target, str_format(arena, "%d", finding->location.line))
           || (finding->function.length > 0 && str_equal(target, finding->function))
           || names_subject(target, finding->subject);
}

static bool lists_id(Arena *arena, Str ids, const char *wanted) {
    Vec list = project_split_ids(arena, ids);
    for (size_t i = 0; i < list.count; i++) {
        if (str_equal(*(Str *)vec_at(&list, i), str_from_cstr(wanted))) {
            return true;
        }
    }
    return false;
}

Str suppress_key_for(const Project *project, const Finding *finding) {
    Arena scratch;
    arena_init(&scratch, 1024);
    Str found = { 0 };
    for (size_t i = 0; i < project->suppress.count && found.length == 0; i++) {
        const ProjectSuppression *entry = vec_at(&project->suppress, i);
        size_t colon;
        if (!split_key(entry->key, &colon)) {
            continue;
        }
        Str file = str_slice(entry->key, 0, colon);
        Str target = str_slice(entry->key, colon + 1, entry->key.length);
        if (glob_match(file, finding->location.file, false)
            && target_matches(&scratch, target, finding)
            && lists_id(&scratch, entry->ids, finding->rule->id)) {
            found = entry->key;
        }
    }
    arena_free(&scratch);
    return found;
}
