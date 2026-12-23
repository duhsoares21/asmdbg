/*
 * server/autodetect.c — a project found in a folder. See autodetect.h.
 *
 * The result has to match the Python version's (ui/project.py) exactly, file order included,
 * so lists of paths are sorted the way Python sorts Path objects (glob_sort_paths).
 */
#include "server/autodetect.h"

#include <stdlib.h>
#include <string.h>

#include "analysis/prototypes.h"
#include "base/file.h"
#include "base/glob.h"
#include "base/str.h"

static bool ends_with_any(Arena *arena, Str name, const char *const *suffixes) {
    Str lower = str_lower(arena, name);
    for (size_t i = 0; suffixes[i] != nullptr; i++) {
        if (str_ends_with(lower, str_from_cstr(suffixes[i]))) {
            return true;
        }
    }
    return false;
}

static bool is_skipped_folder(Str name) {
    /* build-timeflow holds the instrumented copies of the units (*.tf.asm, phase FX3a) */
    static const char *const SKIPPED[] = { ".git", ".idea", "external", "build", "out",
                                           "node_modules", ".venv", "__pycache__",
                                           "build-timeflow" };
    for (size_t i = 0; i < sizeof SKIPPED / sizeof SKIPPED[0]; i++) {
        if (str_equal(name, str_from_cstr(SKIPPED[i]))) {
            return true;
        }
    }
    return str_starts_with(name, STR_LIT("cmake-build"));
}

static void walk(Arena *arena, Str folder, const char *const *suffixes, Vec *found) {
    Vec entries = file_list_folder(arena, folder);
    for (size_t i = 0; i < entries.count; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        Str path = file_join(arena, folder, entry->name);
        if (entry->is_folder) {
            if (!is_skipped_folder(entry->name)) {
                walk(arena, path, suffixes, found);
            }
        } else if (ends_with_any(arena, entry->name, suffixes)) {
            *(Str *)vec_push(found) = path;
        }
    }
}

/* The files under `folder` with one of the suffixes, sorted. */
static Vec find_files(Arena *arena, Str folder, const char *const *suffixes) {
    Vec found;
    vec_init(&found, arena, sizeof(Str));
    walk(arena, folder, suffixes, &found);
    glob_sort_paths(&found);
    return found;
}

/* `path` relative to `root`, with '/' (Python's str(p.relative_to(root)).replace). */
static Str relative_posix(Arena *arena, Str path, Str root) {
    Str relative = file_relative_path(arena, path, root);
    char *copy = arena_alloc(arena, relative.length + 1);
    for (size_t i = 0; i < relative.length; i++) {
        copy[i] = relative.data[i] == '\\' ? '/' : relative.data[i];
    }
    return (Str){ copy, relative.length };
}

/* ------------------------------------------------------------------ build folders */

/* The cmake-build-* folders, cmake-build-debug first, the rest in the file system's order. */
static Vec build_folders(Arena *arena, Str folder) {
    Vec builds;
    vec_init(&builds, arena, sizeof(Str));
    Vec entries = file_list_folder(arena, folder);
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < entries.count; i++) {
            const FileEntry *entry = vec_at(&entries, i);
            bool is_debug = str_equal(entry->name, STR_LIT("cmake-build-debug"));
            if (entry->is_folder && str_starts_with(entry->name, STR_LIT("cmake-build-"))
                && is_debug == (pass == 0)) {
                *(Str *)vec_push(&builds) = file_join(arena, folder, entry->name);
            }
        }
    }
    return builds;
}

/* The newest .exe of the first build folder that has one. On Windows an executable without
   an extension is never looked for: every file counts as executable there. */
static Str newest_program(Arena *arena, const Vec *builds) {
    for (size_t b = 0; b < builds->count; b++) {
        Str build = *(Str *)vec_at(builds, b);
        Vec entries = file_list_folder(arena, build);
        Str best = { 0 };
        uint64_t best_time = 0;
        for (size_t i = 0; i < entries.count; i++) {
            const FileEntry *entry = vec_at(&entries, i);
            Str path = file_join(arena, build, entry->name);
            FileStamp stamp;
            if (entry->is_folder || !str_ends_with(str_lower(arena, entry->name), STR_LIT(".exe"))
                || !file_stamp(path, &stamp)) {
                continue;
            }
            if (best.length == 0 || stamp.write_time > best_time) {
                best = path;
                best_time = stamp.write_time;
            }
        }
        if (best.length > 0) {
            return best;
        }
    }
    return (Str){ 0 };
}

/* Whether the compile_commands.json of `build` lists every .asm; false also when it cannot
   be read. */
static bool lists_every_source(Arena *arena, Str build, const Vec *sources, size_t *missing) {
    Vec units;
    Error error;
    *missing = 0;
    Vec listed;
    vec_init(&listed, arena, sizeof(Str));
    if (nasm_read_compile_commands(arena, build, &units, &error)) {
        for (size_t i = 0; i < units.count; i++) {
            *(Str *)vec_push(&listed) = ((NasmUnit *)vec_at(&units, i))->source;
        }
    }
    for (size_t s = 0; s < sources->count; s++) {
        Str source = *(Str *)vec_at(sources, s);
        bool is_listed = false;
        for (size_t i = 0; i < listed.count && !is_listed; i++) {
            is_listed = file_same_path(*(Str *)vec_at(&listed, i), source);
        }
        *missing += !is_listed;
    }
    return *missing == 0;
}

/* ------------------------------------------------------------------ the CMakeLists */

/* -g -F cv8 (or dwarf) when the CMakeLists passes them to NASM. */
static bool has_debug_flags(Str cmake, Str format) {
    if (!str_find(cmake, STR_LIT("ASM_NASM"), &(size_t){ 0 })) {
        return false;
    }
    for (size_t at = 0; at + 2 <= cmake.length; at++) {
        if (cmake.data[at] != '-' || cmake.data[at + 1] != 'F') {
            continue;
        }
        size_t next = at + 2;
        while (next < cmake.length && str_is_space(cmake.data[next])) {
            next += 1;
        }
        Str rest = str_slice(cmake, next, cmake.length);
        if (str_starts_with(rest, format) && str_is_word_boundary(cmake, next + format.length)) {
            return true;
        }
    }
    return false;
}

/* What target_link_libraries, find_package and link_libraries name, joined. */
static Str linked_libraries(Arena *arena, Str cmake) {
    static const char *const COMMANDS[] = { "target_link_libraries", "find_package",
                                            "link_libraries" };
    Str lower = str_lower(arena, cmake);
    StrBuilder linked;
    str_builder_init(&linked, arena);
    for (size_t at = 0; at < lower.length; at++) {
        for (size_t c = 0; c < sizeof COMMANDS / sizeof COMMANDS[0]; c++) {
            Str command = str_from_cstr(COMMANDS[c]);
            if (!str_starts_with(str_slice(lower, at, lower.length), command)
                || !str_is_word_boundary(lower, at)) {
                continue;
            }
            size_t open = at + command.length;
            while (open < lower.length && str_is_space(lower.data[open])) {
                open += 1;
            }
            if (open == lower.length || lower.data[open] != '(') {
                continue;
            }
            size_t close = open + 1;
            while (close < lower.length && lower.data[close] != ')') {
                close += 1;
            }
            if (close == lower.length) {
                continue;
            }
            if (str_builder_result(&linked).length > 0) {
                str_builder_append_char(&linked, ' ');
            }
            str_builder_append(&linked, str_slice(cmake, open + 1, close));
        }
    }
    return str_builder_result(&linked);
}

/* Whether the CMakeLists links SDL3 (SDL3, SDL3::SDL3, SDL3-static). */
static bool links_sdl3(Arena *arena, Str cmake) {
    Str linked = linked_libraries(arena, cmake);
    for (size_t at = 0; at + 4 <= linked.length; at++) {
        if (memcmp(linked.data + at, "SDL3", 4) == 0 && str_is_word_boundary(linked, at)
            && str_is_word_boundary(linked, at + 4)) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ the settings tree */

static Value *relative_array(Arena *arena, const Vec *paths, Str root) {
    Value *array = value_new_array(arena);
    for (size_t i = 0; i < paths->count; i++) {
        value_array_push(array,
                         value_new_string(arena, relative_posix(arena, *(Str *)vec_at(paths, i),
                                                                root)));
    }
    return array;
}

static Value *abi_rule(Arena *arena, Str match, Str abi) {
    Value *rule = value_new_object(arena);
    value_object_set(rule, STR_LIT("match"), value_new_string(arena, match));
    value_object_set(rule, STR_LIT("abi"), value_new_string(arena, abi));
    return rule;
}

static int compare_names(const void *a, const void *b) {
    Str x = *(const Str *)a;
    Str y = *(const Str *)b;
    int order = memcmp(x.data, y.data, x.length < y.length ? x.length : y.length);
    return order != 0 ? order : (x.length > y.length) - (x.length < y.length);
}

/* internal_abi and abi_rule from the C sources: SysV when a wrapper uses sysv_abi. */
static void set_conventions(Arena *arena, Value *settings, const Vec *c_sources,
                            Vec *notes) {
    Str default_abi = STR_LIT("win64");
    bool has_sysv = false;
    for (size_t i = 0; i < c_sources->count && !has_sysv; i++) {
        Str text;
        Error error;
        has_sysv = file_read_all(arena, *(Str *)vec_at(c_sources, i), &text, &error)
                   && str_find(text, STR_LIT("sysv_abi"), &(size_t){ 0 });
    }
    if (!has_sysv) {
        value_object_set(settings, STR_LIT("internal_abi"), value_new_string(arena, default_abi));
        return;
    }
    value_object_set(settings, STR_LIT("internal_abi"), value_new_string(arena, STR_LIT("sysv")));
    Value *rules = value_new_array(arena);
    /* main is called by the C runtime in the platform's convention, not the internal one. */
    value_array_push(rules, abi_rule(arena, STR_LIT("main"), default_abi));
    value_array_push(rules, abi_rule(arena, STR_LIT("*_sysv"), STR_LIT("sysv")));

    Prototypes prototypes;
    prototypes_init(&prototypes, arena, true);
    Vec none;
    vec_init(&none, arena, sizeof(Str));
    prototypes_load(&prototypes, c_sources, &none, &none);
    Vec names;
    vec_init(&names, arena, sizeof(Str));
    for (size_t i = 0; i < prototypes.functions.entries.count; i++) {
        const MapEntry *entry = vec_at(&prototypes.functions.entries, i);
        const CFunction *function = entry->value;
        if (function->has_sysv_attribute && !str_ends_with(entry->key, STR_LIT("_sysv"))) {
            *(Str *)vec_push(&names) = entry->key;
        }
    }
    qsort(names.items, names.count, sizeof(Str), compare_names);
    for (size_t i = 0; i < names.count; i++) {
        value_array_push(rules, abi_rule(arena, *(Str *)vec_at(&names, i), STR_LIT("sysv")));
    }
    value_object_set(settings, STR_LIT("abi_rule"), rules);
    Str note = STR_LIT("wrappers sysv_abi encontrados: ABI interna = sysv, regra *_sysv");
    if (names.count > 0) {
        note = str_format(arena, "%.*s + %zu funcao(oes) sysv sem o sufixo", STR_PRINT(note),
                          names.count);
    }
    *(Str *)vec_push(notes) = note;
}

static void set_known_externs(Arena *arena, Value *settings, Str cmake, Vec *notes) {
    static const char *const COMMON[] = { "printf", "puts", "putchar", "sprintf", "snprintf",
                                          "malloc", "calloc", "realloc", "free", "memcpy",
                                          "memmove", "memset", "strlen", "strcmp", "exit",
                                          "abort" };
    Value *externs = value_new_array(arena);
    for (size_t i = 0; i < sizeof COMMON / sizeof COMMON[0]; i++) {
        value_array_push(externs, value_new_string(arena, str_from_cstr(COMMON[i])));
    }
    if (links_sdl3(arena, cmake)) {
        value_array_push(externs, value_new_string(arena, STR_LIT("SDL_*")));
        *(Str *)vec_push(notes) = STR_LIT("bibliotecas do CMakeLists (SDL3): externs SDL_* aceitos");
    }
    value_object_set(settings, STR_LIT("known_externs"), externs);
}

/* external/<library>/include folders, for the C prototypes of libraries. */
static void set_c_include_dirs(Arena *arena, Value *settings, Str folder) {
    Str external = file_join(arena, folder, STR_LIT("external"));
    if (!file_is_folder(external)) {
        return;
    }
    Vec dirs;
    vec_init(&dirs, arena, sizeof(Str));
    Vec entries = file_list_folder(arena, external);
    for (size_t i = 0; i < entries.count; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        Str include = file_join(arena, file_join(arena, external, entry->name),
                                STR_LIT("include"));
        if (entry->is_folder && (file_is_folder(include) || file_exists(include))) {
            *(Str *)vec_push(&dirs) = include;
        }
    }
    glob_sort_paths(&dirs);
    value_object_set(settings, STR_LIT("c_include_dirs"), relative_array(arena, &dirs, folder));
}

static void work_out_settings(Arena *arena, Str folder, const Vec *builds,
                              AutodetectResult *result) {
    static const char *const ASM[] = { ".asm", ".nasm", nullptr };
    static const char *const C[] = { ".c", nullptr };
    static const char *const INC[] = { ".inc", nullptr };
    Vec sources = find_files(arena, folder, ASM);
    Vec c_sources = find_files(arena, folder, C);
    Vec includes = find_files(arena, folder, INC);
    Vec include_dirs;
    vec_init(&include_dirs, arena, sizeof(Str));
    for (size_t i = 0; i < includes.count; i++) {
        Str dir = file_folder_of(*(Str *)vec_at(&includes, i));
        bool is_known = false;
        for (size_t j = 0; j < include_dirs.count && !is_known; j++) {
            is_known = str_equal(*(Str *)vec_at(&include_dirs, j), dir);
        }
        if (!is_known) {
            *(Str *)vec_push(&include_dirs) = dir;
        }
    }
    glob_sort_paths(&include_dirs);
    Str cmake_path = file_join(arena, folder, STR_LIT("CMakeLists.txt"));
    Str cmake = { 0 };
    Error error;
    if (file_exists(cmake_path) && !file_read_all(arena, cmake_path, &cmake, &error)) {
        cmake = (Str){ 0 };
    }

    Value *settings = value_new_object(arena);
    Value *entry_points = value_new_array(arena);
    value_array_push(entry_points, value_new_string(arena, STR_LIT("main")));
    value_object_set(settings, STR_LIT("entry_points"), entry_points);
    value_object_set(settings, STR_LIT("default_abi"), value_new_string(arena, STR_LIT("win64")));

    Str build_dir = { 0 };
    for (size_t b = 0; b < builds->count; b++) {
        Str build = *(Str *)vec_at(builds, b);
        if (!file_exists(file_join(arena, build, STR_LIT("compile_commands.json")))) {
            continue;
        }
        size_t missing;
        if (lists_every_source(arena, build, &sources, &missing)) {
            build_dir = build;
        } else {
            *(Str *)vec_push(&result->notes)
                = str_format(arena, "%.*s/compile_commands.json nao lista %zu .asm: usando as "
                             "fontes da pasta", STR_PRINT(file_name_of(build)), missing);
        }
        break;
    }
    if (build_dir.length > 0) {
        value_object_set(settings, STR_LIT("build_dir"),
                         value_new_string(arena, file_relative_path(arena, build_dir, folder)));
    } else {
        value_object_set(settings, STR_LIT("sources"), relative_array(arena, &sources, folder));
        value_object_set(settings, STR_LIT("include_dirs"),
                         relative_array(arena, &include_dirs, folder));
        if (str_find(cmake, STR_LIT("WIN32"), &(size_t){ 0 })) {
            Value *defines = value_new_array(arena);
            value_array_push(defines, value_new_string(arena, STR_LIT("WIN32")));
            value_object_set(settings, STR_LIT("defines"), defines);
        }
        if (has_debug_flags(cmake, STR_LIT("cv8"))) {
            Value *flags = value_new_array(arena);
            value_array_push(flags, value_new_string(arena, STR_LIT("-g")));
            value_array_push(flags, value_new_string(arena, STR_LIT("-Fcv8")));
            value_object_set(settings, STR_LIT("nasm_flags"), flags);
        }
        if (builds->count > 0) {
            value_object_set(settings, STR_LIT("cwd"),
                             value_new_string(arena, file_name_of(*(Str *)vec_at(builds, 0))));
        }
    }
    value_object_set(settings, STR_LIT("c_sources"), relative_array(arena, &c_sources, folder));
    set_conventions(arena, settings, &c_sources, &result->notes);
    set_known_externs(arena, settings, cmake, &result->notes);
    set_c_include_dirs(arena, settings, folder);
    *(Str *)vec_push(&result->notes)
        = str_format(arena, "configuracao automatica: %zu .asm, %zu .c", sources.count,
                     c_sources.count);
    result->settings = settings;
}

bool autodetect_folder(Arena *arena, Str folder, AutodetectResult *result, Error *error) {
    *result = (AutodetectResult){ .root = file_full_path(arena, folder) };
    vec_init(&result->notes, arena, sizeof(Str));
    Vec builds = build_folders(arena, result->root);
    result->program = newest_program(arena, &builds);
    Str toml = file_join(arena, result->root, STR_LIT("asmdbg.toml"));
    if (file_exists(toml)) {
        *(Str *)vec_push(&result->notes) = STR_LIT("usando asmdbg.toml da pasta");
        result->config = toml;
        return true;
    }
    work_out_settings(arena, result->root, &builds, result);
    return project_from_value(arena, result->settings, result->root, &result->project, error);
}
