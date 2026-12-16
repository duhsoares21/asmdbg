/*
 * analysis/project.c — reading asmdbg.toml into a Project.
 *
 * The file is parsed by base/toml into a tree of values; this file walks the tree, checks the
 * type of each value it reads (a wrong type is reported here, where it enters, and nowhere
 * else), and turns relative paths into absolute ones. The messages are the Python version's,
 * since the UI shows them.
 */
#include "analysis/project.h"

#include "base/file.h"
#include "base/glob.h"
#include "base/toml.h"

/* ------------------------------------------------------------------ reading values */

/* The string member `key`, or `fallback` when the table has none. */
static bool read_string(const Value *table, const char *key, Str fallback, Str *result,
                        Error *error) {
    const Value *value = value_object_get(table, str_from_cstr(key));
    if (value == nullptr) {
        *result = fallback;
        return true;
    }
    if (value->kind != VALUE_STRING) {
        error_set(error, "%s: esperado texto", key);
        return false;
    }
    *result = value->string;
    return true;
}

/* A string or integer as text: [suppress] values and keys are read with Python's str(). */
static bool read_text(Arena *arena, const Value *value, const char *what, Str *result,
                      Error *error) {
    if (value->kind == VALUE_STRING) {
        *result = value->string;
        return true;
    }
    if (value->kind == VALUE_INTEGER) {
        *result = str_format(arena, "%lld", (long long)value->integer);
        return true;
    }
    error_set(error, "%s: esperado texto", what);
    return false;
}

/* The list of strings `key`; `fallback` (may be nullptr: empty) when the table has none. */
static bool read_strings(Arena *arena, const Value *table, const char *key,
                         const char *fallback, Vec *result, Error *error) {
    vec_init(result, arena, sizeof(Str));
    const Value *list = value_object_get(table, str_from_cstr(key));
    if (list == nullptr) {
        if (fallback != nullptr) {
            *(Str *)vec_push(result) = str_from_cstr(fallback);
        }
        return true;
    }
    if (list->kind != VALUE_ARRAY) {
        error_set(error, "%s: esperada uma lista", key);
        return false;
    }
    for (size_t i = 0; i < list->items.count; i++) {
        const Value *item = value_array_at(list, i);
        if (item->kind != VALUE_STRING) {
            error_set(error, "%s: esperada uma lista de textos", key);
            return false;
        }
        *(Str *)vec_push(result) = item->string;
    }
    return true;
}

static Str absolute(Arena *arena, Str root, Str path) {
    return file_full_path(arena, file_join(arena, root, path));
}

/* An optional path: absolute, or empty when the setting is missing or empty. */
static bool read_path(Arena *arena, const Value *table, const char *key, Str root, Str *result,
                      Error *error) {
    if (!read_string(table, key, (Str){ 0 }, result, error)) {
        return false;
    }
    if (result->length > 0) {
        *result = absolute(arena, root, *result);
    }
    return true;
}

/* A list of paths; an entry with a pattern adds every match, sorted. */
static bool read_paths(Arena *arena, const Value *table, const char *key, Str root, Vec *result,
                       Error *error) {
    Vec entries;
    if (!read_strings(arena, table, key, nullptr, &entries, error)) {
        return false;
    }
    vec_init(result, arena, sizeof(Str));
    for (size_t i = 0; i < entries.count; i++) {
        Str entry = *(Str *)vec_at(&entries, i);
        if (!glob_is_pattern(entry)) {
            *(Str *)vec_push(result) = absolute(arena, root, entry);
            continue;
        }
        Vec matches = glob_files(arena, root, entry);
        for (size_t k = 0; k < matches.count; k++) {
            Str *match = vec_at(&matches, k);
            *match = file_full_path(arena, *match);
        }
        glob_sort_paths(&matches);
        for (size_t k = 0; k < matches.count; k++) {
            *(Str *)vec_push(result) = *(Str *)vec_at(&matches, k);
        }
    }
    return true;
}

static bool read_abi(const Value *table, const char *key, const Abi **abi, Error *error) {
    Str name;
    if (!read_string(table, key, STR_LIT("sysv"), &name, error)) {
        return false;
    }
    *abi = abi_find(name);
    if (*abi == nullptr) {
        error_set(error, "ABI desconhecida: '%.*s' (use ('sysv', 'win64'))", STR_PRINT(name));
        return false;
    }
    return true;
}

static bool read_abi_rules(Arena *arena, const Value *table, Vec *rules, Error *error) {
    vec_init(rules, arena, sizeof(ProjectAbiRule));
    const Value *list = value_object_get(table, STR_LIT("abi_rule"));
    if (list == nullptr) {
        return true;
    }
    if (list->kind != VALUE_ARRAY) {
        error_set(error, "abi_rule: esperada uma lista de tabelas");
        return false;
    }
    for (size_t i = 0; i < list->items.count; i++) {
        const Value *entry = value_array_at(list, i);
        Str pattern;
        Str abi_name;
        if (entry->kind != VALUE_OBJECT
            || !read_string(entry, "match", (Str){ 0 }, &pattern, error)
            || !read_string(entry, "abi", (Str){ 0 }, &abi_name, error)) {
            error_set(error, "abi_rule: cada regra precisa de match e abi (textos)");
            return false;
        }
        ProjectAbiRule *rule = vec_push(rules);
        rule->pattern = pattern;
        rule->abi = abi_find(abi_name);
        if (rule->abi == nullptr) {
            error_set(error, "ABI desconhecida: '%.*s' (use ('sysv', 'win64'))",
                      STR_PRINT(abi_name));
            return false;
        }
    }
    return true;
}

static bool read_target(const Value *table, ProjectTarget *target, Error *error) {
    Str name;
    if (!read_string(table, "target", (Str){ 0 }, &name, error)) {
        return false;
    }
    if (name.length == 0) {
        *target = PROJECT_X86_64;
    } else if (str_equal(name, STR_LIT("com"))) {
        *target = PROJECT_DOS_COM;
    } else if (str_equal(name, STR_LIT("exe"))) {
        *target = PROJECT_DOS_EXE;
    } else {
        error_set(error, "target desconhecido: '%.*s' (use '' ou 'com' ou 'exe')",
                  STR_PRINT(name));
        return false;
    }
    return true;
}

static bool read_types(Arena *arena, const Value *table, Vec *types, Error *error) {
    vec_init(types, arena, sizeof(ProjectType));
    const Value *object = value_object_get(table, STR_LIT("types"));
    if (object == nullptr) {
        return true;
    }
    if (object->kind != VALUE_OBJECT) {
        error_set(error, "types: esperada uma tabela");
        return false;
    }
    for (size_t i = 0; i < object->members.count; i++) {
        const ValueMember *member = vec_at(&object->members, i);
        if (member->value->kind != VALUE_STRING) {
            error_set(error, "types: o tipo de %.*s deve ser texto", STR_PRINT(member->key));
            return false;
        }
        *(ProjectType *)vec_push(types) = (ProjectType){ member->key, member->value->string };
    }
    return true;
}

/* ------------------------------------------------------------------ suppressions */

/* The entries of a [suppress] table, as text. */
static bool read_suppress_table(Arena *arena, const Value *table, Vec *entries, Error *error) {
    vec_init(entries, arena, sizeof(ProjectSuppression));
    const Value *object = value_object_get(table, STR_LIT("suppress"));
    if (object == nullptr) {
        return true;
    }
    if (object->kind != VALUE_OBJECT) {
        error_set(error, "suppress: esperada uma tabela");
        return false;
    }
    for (size_t i = 0; i < object->members.count; i++) {
        const ValueMember *member = vec_at(&object->members, i);
        ProjectSuppression *entry = vec_push(entries);
        entry->key = member->key;
        if (!read_text(arena, member->value, "suppress", &entry->ids, error)) {
            return false;
        }
    }
    return true;
}

Vec project_split_ids(Arena *arena, Str ids) {
    Vec list;
    vec_init(&list, arena, sizeof(Str));
    size_t start = 0;
    for (size_t at = 0; at <= ids.length; at++) {
        if (at == ids.length || ids.data[at] == ',') {
            Str id = str_trim(str_slice(ids, start, at));
            if (id.length > 0) {
                *(Str *)vec_push(&list) = id;
            }
            start = at + 1;
        }
    }
    return list;
}

/* Adds to `list` (Str) the IDs of `ids` it does not have yet. */
static void add_ids(Arena *arena, Vec *list, Str ids) {
    Vec new_ids = project_split_ids(arena, ids);
    for (size_t n = 0; n < new_ids.count; n++) {
        Str id = *(Str *)vec_at(&new_ids, n);
        bool known = false;
        for (size_t i = 0; i < list->count && !known; i++) {
            known = str_equal(*(Str *)vec_at(list, i), id);
        }
        if (!known) {
            *(Str *)vec_push(list) = id;
        }
    }
}

/* Joins two [suppress] tables: the same key gets the IDs of both, without repeats. */
static Vec merge_suppressions(Arena *arena, const Vec *first, const Vec *second) {
    Vec keys;               /* Str */
    Vec id_lists;           /* Vec of Str, one per key */
    vec_init(&keys, arena, sizeof(Str));
    vec_init(&id_lists, arena, sizeof(Vec));
    const Vec *tables[] = { first, second };
    for (size_t t = 0; t < 2; t++) {
        for (size_t i = 0; i < tables[t]->count; i++) {
            const ProjectSuppression *entry = vec_at(tables[t], i);
            size_t k = 0;
            while (k < keys.count && !str_equal(*(Str *)vec_at(&keys, k), entry->key)) {
                k += 1;
            }
            if (k == keys.count) {
                *(Str *)vec_push(&keys) = entry->key;
                vec_init(vec_push(&id_lists), arena, sizeof(Str));
            }
            add_ids(arena, vec_at(&id_lists, k), entry->ids);
        }
    }

    Vec merged;
    vec_init(&merged, arena, sizeof(ProjectSuppression));
    for (size_t k = 0; k < keys.count; k++) {
        const Vec *ids = vec_at(&id_lists, k);
        if (ids->count == 0) {
            continue;
        }
        StrBuilder joined;
        str_builder_init(&joined, arena);
        for (size_t i = 0; i < ids->count; i++) {
            if (i > 0) {
                str_builder_append_char(&joined, ',');
            }
            str_builder_append(&joined, *(Str *)vec_at(ids, i));
        }
        ProjectSuppression *entry = vec_push(&merged);
        entry->key = *(Str *)vec_at(&keys, k);
        entry->ids = str_builder_result(&joined);
    }
    return merged;
}

/* ------------------------------------------------------------------ files of .asmdbg/ */

/* Parses `root`/`name` when it exists; *tree stays nullptr when it does not. */
static bool read_local_file(Arena *arena, Str root, const char *name, Value **tree,
                            Error *error) {
    *tree = nullptr;
    Str path = file_join(arena, root, str_from_cstr(name));
    if (!file_exists(path)) {
        return true;
    }
    Str text;
    if (!file_read_all(arena, path, &text, error) || !toml_parse(arena, text, tree, error)) {
        error_prefix(error, "%s", name);
        return false;
    }
    return true;
}

/* .asmdbg/run.toml: what the UI edited wins over asmdbg.toml. A value of the wrong type is
   ignored, as in the Python version; so is an argument that is not text. */
static void apply_local_run(const Value *run, Project *project, Str root, Arena *arena) {
    const Value *args = value_object_get(run, STR_LIT("args"));
    if (args != nullptr && args->kind == VALUE_ARRAY) {
        vec_init(&project->args, arena, sizeof(Str));
        for (size_t i = 0; i < args->items.count; i++) {
            const Value *item = value_array_at(args, i);
            if (item->kind == VALUE_STRING) {
                *(Str *)vec_push(&project->args) = item->string;
            }
        }
    }
    const Value *workdir = value_object_get(run, STR_LIT("workdir"));
    if (workdir != nullptr && workdir->kind == VALUE_STRING) {
        project->workdir = workdir->string.length > 0 ? absolute(arena, root, workdir->string)
                                                     : (Str){ 0 };
    }
    const Value *build_type = value_object_get(run, STR_LIT("build_type"));
    if (build_type != nullptr && build_type->kind == VALUE_STRING
        && (str_equal(build_type->string, STR_LIT("Debug"))
            || str_equal(build_type->string, STR_LIT("Release")))) {
        project->build_type = build_type->string;
    }
}

/* ------------------------------------------------------------------ the whole file */

bool project_from_value(Arena *arena, const Value *settings, Str root, Project *project,
                        Error *error) {
    *project = (Project){ 0 };
    /* Without a final slash, as Python's Path.resolve() gives it (messages show the root). */
    root = file_full_path(arena, root);
    if (root.length > 3 && (root.data[root.length - 1] == '\\' || root.data[root.length - 1] == '/')) {
        root = str_slice(root, 0, root.length - 1);
    }
    project->root = root;
    Value *local_suppress;
    Value *local_run;
    bool ok = read_path(arena, settings, "build_dir", root, &project->build_dir, error)
              && read_paths(arena, settings, "sources", root, &project->sources, error)
              && read_strings(arena, settings, "defines", nullptr, &project->defines, error)
              && read_paths(arena, settings, "include_dirs", root, &project->include_dirs, error)
              && read_strings(arena, settings, "entry_points", "main", &project->entry_points,
                              error)
              && read_abi(settings, "default_abi", &project->default_abi, error)
              && read_abi(settings, "internal_abi", &project->internal_abi, error)
              && read_abi_rules(arena, settings, &project->abi_rules, error)
              && read_target(settings, &project->target, error)
              && read_paths(arena, settings, "c_sources", root, &project->c_sources, error)
              && read_paths(arena, settings, "c_include_dirs", root, &project->c_include_dirs,
                            error)
              && read_strings(arena, settings, "known_externs", nullptr,
                              &project->known_externs, error)
              && read_types(arena, settings, &project->types, error)
              && read_suppress_table(arena, settings, &project->suppress_config, error)
              && read_local_file(arena, root, ".asmdbg/suppress.toml", &local_suppress, error)
              && read_local_file(arena, root, ".asmdbg/run.toml", &local_run, error)
              && read_string(settings, "format", (Str){ 0 }, &project->format, error)
              && read_string(settings, "nasm", (Str){ 0 }, &project->nasm, error)
              && read_strings(arena, settings, "nasm_flags", nullptr, &project->nasm_flags, error)
              && read_path(arena, settings, "cwd", root, &project->cwd, error)
              && read_path(arena, settings, "program", root, &project->program, error)
              && read_strings(arena, settings, "args", nullptr, &project->args, error)
              && read_path(arena, settings, "workdir", root, &project->workdir, error)
              && read_string(settings, "build_type", STR_LIT("Debug"), &project->build_type,
                             error)
              && read_path(arena, settings, "output", root, &project->output, error);
    if (!ok) {
        return false;
    }

    vec_init(&project->suppress_local, arena, sizeof(ProjectSuppression));
    if (local_suppress != nullptr
        && !read_suppress_table(arena, local_suppress, &project->suppress_local, error)) {
        error_prefix(error, ".asmdbg/suppress.toml");
        return false;
    }
    project->suppress = merge_suppressions(arena, &project->suppress_config,
                                           &project->suppress_local);
    if (local_run != nullptr) {
        apply_local_run(local_run, project, root, arena);
    }
    return true;
}

bool project_load(Arena *arena, Str path, Str root, Project *project, Error *error) {
    Str text;
    Value *settings;
    if (!file_read_all(arena, path, &text, error) || !toml_parse(arena, text, &settings, error)) {
        error_prefix(error, "%.*s", STR_PRINT(path));
        return false;
    }
    if (root.length == 0) {
        root = file_folder_of(file_full_path(arena, path));
    }
    return project_from_value(arena, settings, root, project, error);
}

/* ------------------------------------------------------------------ derived values */

bool project_is_dos(const Project *project) {
    return project->target != PROJECT_X86_64;
}

Str project_nasm_format(const Project *project) {
    if (project->format.length > 0) {
        return project->format;
    }
    switch (project->target) {
    case PROJECT_DOS_COM:
        return STR_LIT("bin");
    case PROJECT_DOS_EXE:
        return STR_LIT("obj");
    case PROJECT_X86_64:
        break;
    }
    return project->default_abi == &ABI_WIN64 ? STR_LIT("win64") : STR_LIT("elf64");
}

const Abi *project_abi_of(const Project *project, Str name, bool is_internal) {
    if (name.length > 0) {
        for (size_t i = 0; i < project->abi_rules.count; i++) {
            const ProjectAbiRule *rule = vec_at(&project->abi_rules, i);
            if (glob_match(rule->pattern, name, false)) {
                return rule->abi;
            }
        }
    }
    return is_internal ? project->internal_abi : project->default_abi;
}

bool project_allows_no_asm(const Project *project) {
    return !project_is_dos(project) && project->sources.count == 0
           && project->c_sources.count > 0;
}

NasmProjectSources project_sources(const Project *project, Str toolchain_nasm) {
    return (NasmProjectSources){
        .root = project->root,
        .cwd = project->cwd,
        .build_dir = project->build_dir,
        .sources = project->sources,
        .defines = project->defines,
        .include_dirs = project->include_dirs,
        .nasm_flags = project->nasm_flags,
        .format = project_nasm_format(project),
        .nasm = project->nasm,
        .toolchain_nasm = toolchain_nasm,
        .overlay = project->overlay,
        .allows_no_units = project_allows_no_asm(project),
    };
}
