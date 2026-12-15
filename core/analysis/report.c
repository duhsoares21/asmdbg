/*
 * analysis/report.c — the three report formats.
 *
 * JSON and SARIF are built as a tree of values and written by base/json with an indent of
 * two, which gives exactly what Python's json.dumps(indent=2, ensure_ascii=False) gave.
 */
#include "analysis/report.h"

#include <stdlib.h>
#include <string.h>

#include "base/json.h"

static Value *location_value(Arena *arena, FindingLocation location) {
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("file"), value_new_string(arena, location.file));
    value_object_set(object, STR_LIT("line"), value_new_integer(arena, location.line));
    return object;
}

/* A text, or null when it is empty (Python's None). */
static Value *optional_string(Arena *arena, Str text) {
    return text.length > 0 ? value_new_string(arena, text) : value_new_null(arena);
}

static Value *cstring(Arena *arena, const char *text) {
    return value_new_string(arena, str_from_cstr(text));
}

Value *report_finding_value(Arena *arena, const Finding *finding) {
    const CatalogRule *rule = finding->rule;
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("id"), cstring(arena, rule->id));
    value_object_set(object, STR_LIT("title"), cstring(arena, rule->title));
    value_object_set(object, STR_LIT("hint"), cstring(arena, rule->hint));
    value_object_set(object, STR_LIT("severity"),
                     value_new_string(arena, catalog_severity_name(rule->severity)));
    value_object_set(object, STR_LIT("message"), value_new_string(arena, finding->message));
    value_object_set(object, STR_LIT("location"), location_value(arena, finding->location));
    value_object_set(object, STR_LIT("function"), optional_string(arena, finding->function));
    value_object_set(object, STR_LIT("subject"), optional_string(arena, finding->subject));
    Value *chain = value_new_array(arena);
    for (size_t i = 0; i < finding->chain.count; i++) {
        value_array_push(chain, value_new_string(arena, *(Str *)vec_at(&finding->chain, i)));
    }
    value_object_set(object, STR_LIT("chain"), chain);
    value_object_set(object, STR_LIT("origin"), finding->has_origin
                                                    ? location_value(arena, finding->origin)
                                                    : value_new_null(arena));
    Value *related = value_new_array(arena);
    for (size_t i = 0; i < finding->related.count; i++) {
        FindingLocation *place = vec_at(&finding->related, i);
        value_array_push(related, location_value(arena, *place));
    }
    value_object_set(object, STR_LIT("related"), related);
    return object;
}

static Str written(Arena *arena, const Value *document) {
    StrBuilder builder;
    str_builder_init(&builder, arena);
    json_write(&builder, document, 2);
    str_builder_append_char(&builder, '\n');
    return str_builder_result(&builder);
}

static void append_chain(StrBuilder *text, const Finding *finding) {
    for (size_t i = 0; i < finding->chain.count; i++) {
        if (i > 0) {
            str_builder_append(text, STR_LIT(" -> "));
        }
        str_builder_append(text, *(Str *)vec_at(&finding->chain, i));
    }
}

/* ------------------------------------------------------------------ text */

Str report_text(Arena *arena, const Vec *findings) {
    StrBuilder text;
    str_builder_init(&text, arena);
    size_t errors = 0;
    for (size_t i = 0; i < findings->count; i++) {
        const Finding *finding = *(Finding **)vec_at(findings, i);
        const CatalogRule *rule = finding->rule;
        if (rule->severity == CATALOG_ERROR) {
            errors += 1;
        }
        str_builder_append_format(&text, "%.*s:%d: %.*s %s: %.*s",
                                  STR_PRINT(finding->location.file), finding->location.line,
                                  STR_PRINT(catalog_severity_name(rule->severity)), rule->id,
                                  STR_PRINT(finding->message));
        if (finding->function.length > 0) {
            str_builder_append_format(&text, " [em %.*s]", STR_PRINT(finding->function));
        }
        str_builder_append_char(&text, '\n');
        if (finding->chain.count > 0) {
            str_builder_append(&text, STR_LIT("    cadeia: "));
            append_chain(&text, finding);
            str_builder_append_char(&text, '\n');
        }
        if (finding->has_origin) {
            str_builder_append_format(&text,
                                      "    origem: %.*s:%d (call onde o desalinhamento entrou)\n",
                                      STR_PRINT(finding->origin.file), finding->origin.line);
        }
        for (size_t k = 0; k < finding->related.count; k++) {
            FindingLocation *place = vec_at(&finding->related, k);
            str_builder_append_format(&text, "    relacionado: %.*s:%d\n", STR_PRINT(place->file),
                                      place->line);
        }
        str_builder_append_format(&text, "    como corrigir: %s\n", rule->hint);
    }
    str_builder_append_format(&text, "%zu achado(s): %zu erro(s), %zu aviso(s)\n",
                              findings->count, errors, findings->count - errors);
    return str_builder_result(&text);
}

/* ------------------------------------------------------------------ JSON */

Str report_json(Arena *arena, const Vec *findings, Str version) {
    Value *document = value_new_object(arena);
    value_object_set(document, STR_LIT("tool"), value_new_string(arena, STR_LIT("asmdbg")));
    value_object_set(document, STR_LIT("version"), value_new_string(arena, version));
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < findings->count; i++) {
        value_array_push(list, report_finding_value(arena, *(Finding **)vec_at(findings, i)));
    }
    value_object_set(document, STR_LIT("findings"), list);
    return written(arena, document);
}

/* ------------------------------------------------------------------ SARIF */

static Value *text_object(Arena *arena, Str text) {
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("text"), value_new_string(arena, text));
    return object;
}

static Str sarif_level(const CatalogRule *rule) {
    return rule->severity == CATALOG_ERROR ? STR_LIT("error") : STR_LIT("warning");
}

/* {"physicalLocation": {"artifactLocation": {...}, "region": {"startLine": n}}} */
static Value *physical_location(Arena *arena, FindingLocation location) {
    Value *artifact = value_new_object(arena);
    value_object_set(artifact, STR_LIT("uri"), value_new_string(arena, location.file));
    value_object_set(artifact, STR_LIT("uriBaseId"), value_new_string(arena, STR_LIT("SRCROOT")));
    Value *region = value_new_object(arena);
    value_object_set(region, STR_LIT("startLine"), value_new_integer(arena, location.line));
    Value *physical = value_new_object(arena);
    value_object_set(physical, STR_LIT("artifactLocation"), artifact);
    value_object_set(physical, STR_LIT("region"), region);
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("physicalLocation"), physical);
    return object;
}

static int compare_rule_ids(const void *left, const void *right) {
    const CatalogRule *const *a = left;
    const CatalogRule *const *b = right;
    return strcmp((*a)->id, (*b)->id);
}

static Value *sarif_rules(Arena *arena, const CatalogRule **sorted, size_t count) {
    Value *rules = value_new_array(arena);
    for (size_t i = 0; i < count; i++) {
        const CatalogRule *rule = sorted[i];
        Value *configuration = value_new_object(arena);
        value_object_set(configuration, STR_LIT("level"),
                         value_new_string(arena, sarif_level(rule)));
        Value *entry = value_new_object(arena);
        value_object_set(entry, STR_LIT("id"), cstring(arena, rule->id));
        value_object_set(entry, STR_LIT("name"), cstring(arena, rule->id));
        value_object_set(entry, STR_LIT("shortDescription"),
                         text_object(arena, str_from_cstr(rule->title)));
        value_object_set(entry, STR_LIT("help"), text_object(arena, str_from_cstr(rule->hint)));
        value_object_set(entry, STR_LIT("defaultConfiguration"), configuration);
        value_array_push(rules, entry);
    }
    return rules;
}

static Value *sarif_result(Arena *arena, const Finding *finding, size_t rule_index) {
    StrBuilder message;
    str_builder_init(&message, arena);
    str_builder_append(&message, finding->message);
    if (finding->chain.count > 0) {
        str_builder_append(&message, STR_LIT(" (cadeia: "));
        append_chain(&message, finding);
        str_builder_append_char(&message, ')');
    }
    Value *result = value_new_object(arena);
    value_object_set(result, STR_LIT("ruleId"), cstring(arena, finding->rule->id));
    value_object_set(result, STR_LIT("ruleIndex"), value_new_integer(arena, (int64_t)rule_index));
    value_object_set(result, STR_LIT("level"), value_new_string(arena, sarif_level(finding->rule)));
    value_object_set(result, STR_LIT("message"), text_object(arena, str_builder_result(&message)));
    Value *locations = value_new_array(arena);
    value_array_push(locations, physical_location(arena, finding->location));
    value_object_set(result, STR_LIT("locations"), locations);

    size_t related_count = finding->related.count + (finding->has_origin ? 1 : 0);
    if (related_count > 0) {
        Value *related = value_new_array(arena);
        for (size_t k = 0; k < related_count; k++) {
            FindingLocation place = k < finding->related.count
                                        ? *(FindingLocation *)vec_at(&finding->related, k)
                                        : finding->origin;
            Value *entry = physical_location(arena, place);
            value_object_set(entry, STR_LIT("id"), value_new_integer(arena, (int64_t)k));
            value_array_push(related, entry);
        }
        value_object_set(result, STR_LIT("relatedLocations"), related);
    }
    if (finding->function.length > 0) {
        Value *properties = value_new_object(arena);
        value_object_set(properties, STR_LIT("function"),
                         value_new_string(arena, finding->function));
        value_object_set(result, STR_LIT("properties"), properties);
    }
    return result;
}

Str report_sarif(Arena *arena, const Vec *findings, Str version) {
    size_t rule_count = catalog_count();
    const CatalogRule **sorted = arena_alloc(arena, rule_count * sizeof(CatalogRule *));
    for (size_t i = 0; i < rule_count; i++) {
        sorted[i] = catalog_rule(i);
    }
    qsort(sorted, rule_count, sizeof(CatalogRule *), compare_rule_ids);

    Value *results = value_new_array(arena);
    for (size_t i = 0; i < findings->count; i++) {
        const Finding *finding = *(Finding **)vec_at(findings, i);
        size_t index = 0;
        while (sorted[index] != finding->rule) {
            index += 1;
        }
        value_array_push(results, sarif_result(arena, finding, index));
    }

    Value *driver = value_new_object(arena);
    value_object_set(driver, STR_LIT("name"), value_new_string(arena, STR_LIT("asmdbg")));
    value_object_set(driver, STR_LIT("version"), value_new_string(arena, version));
    value_object_set(driver, STR_LIT("informationUri"),
                     value_new_string(arena, STR_LIT("https://example.invalid/asmdbg")));
    value_object_set(driver, STR_LIT("rules"), sarif_rules(arena, sorted, rule_count));
    Value *tool = value_new_object(arena);
    value_object_set(tool, STR_LIT("driver"), driver);
    Value *root_uri = value_new_object(arena);
    value_object_set(root_uri, STR_LIT("uri"), value_new_string(arena, STR_LIT("./")));
    Value *bases = value_new_object(arena);
    value_object_set(bases, STR_LIT("SRCROOT"), root_uri);
    Value *run = value_new_object(arena);
    value_object_set(run, STR_LIT("tool"), tool);
    value_object_set(run, STR_LIT("originalUriBaseIds"), bases);
    value_object_set(run, STR_LIT("results"), results);
    Value *runs = value_new_array(arena);
    value_array_push(runs, run);

    Value *document = value_new_object(arena);
    Str schema = STR_LIT("https://json.schemastore.org/sarif-2.1.0.json");
    value_object_set(document, STR_LIT("$schema"), value_new_string(arena, schema));
    value_object_set(document, STR_LIT("version"), value_new_string(arena, STR_LIT("2.1.0")));
    value_object_set(document, STR_LIT("runs"), runs);
    return written(arena, document);
}
