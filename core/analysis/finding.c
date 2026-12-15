/*
 * analysis/finding.c — findings, the list that keeps one of each, and their order.
 */
#include "analysis/finding.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

Finding *finding_new(Arena *arena, const char *rule_id, FindingLocation location, Str message,
                     Str function) {
    Finding *finding = arena_alloc(arena, sizeof(Finding));
    finding->rule = catalog_find(str_from_cstr(rule_id));
    assert(finding->rule != nullptr);
    finding->location = location;
    finding->message = message;
    finding->function = function;
    vec_init(&finding->related, arena, sizeof(FindingLocation));
    vec_init(&finding->chain, arena, sizeof(Str));
    return finding;
}

/* The key that makes two findings the same one. The parts are joined with a byte that no
   file name, rule id or subject contains. */
static Str identity(Arena *arena, const char *rule_id, FindingLocation location, Str subject) {
    return str_format(arena, "%s\x01%.*s\x01%d\x01%.*s", rule_id, STR_PRINT(location.file),
                      location.line, STR_PRINT(subject));
}

void finding_list_init(FindingList *list, Arena *arena) {
    vec_init(&list->items, arena, sizeof(Finding *));
    map_init(&list->index, arena);
}

Finding *finding_list_add(FindingList *list, Finding *finding) {
    Str key = identity(list->items.arena, finding->rule->id, finding->location, finding->subject);
    Finding *existing = map_get(&list->index, key);
    if (existing != nullptr) {
        return existing;
    }
    map_put(&list->index, key, finding);
    *(Finding **)vec_push(&list->items) = finding;
    return finding;
}

Finding *finding_list_find(const FindingList *list, const char *rule_id,
                           FindingLocation location, Str subject) {
    Arena scratch;
    arena_init(&scratch, 1024);
    Finding *found = map_get(&list->index, identity(&scratch, rule_id, location, subject));
    arena_free(&scratch);
    return found;
}

/* ------------------------------------------------------------------ order */

typedef struct {
    const Finding *finding;
    size_t position;            /* where it was before sorting: breaks ties */
} SortEntry;

static int compare_text(Str a, Str b) {
    size_t length = a.length < b.length ? a.length : b.length;
    int difference = memcmp(a.data, b.data, length);
    if (difference != 0) {
        return difference;
    }
    return (a.length > b.length) - (a.length < b.length);
}

static int compare_entries(const void *left, const void *right) {
    const SortEntry *a = left;
    const SortEntry *b = right;
    int difference = compare_text(a->finding->location.file, b->finding->location.file);
    if (difference == 0) {
        difference = (a->finding->location.line > b->finding->location.line)
                     - (a->finding->location.line < b->finding->location.line);
    }
    if (difference == 0) {
        difference = strcmp(a->finding->rule->id, b->finding->rule->id);
    }
    if (difference == 0) {
        difference = (a->position > b->position) - (a->position < b->position);
    }
    return difference;
}

void finding_sort(Vec *findings) {
    Arena scratch;
    arena_init(&scratch, 4096);
    SortEntry *entries = arena_alloc(&scratch, (findings->count + 1) * sizeof(SortEntry));
    Finding **items = findings->items;
    for (size_t i = 0; i < findings->count; i++) {
        entries[i] = (SortEntry){ items[i], i };
    }
    qsort(entries, findings->count, sizeof(SortEntry), compare_entries);
    for (size_t i = 0; i < findings->count; i++) {
        items[i] = (Finding *)entries[i].finding;
    }
    arena_free(&scratch);
}
