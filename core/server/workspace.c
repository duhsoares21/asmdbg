/*
 * server/workspace.c — the commands about the project itself. See workspace.h.
 *
 * Each command answers what the Python version's cmd_* answered (asmdbg/ui/server.py), with
 * the same keys in the same order and the same messages.
 */
#include "server/workspace.h"

#include <stdlib.h>
#include <string.h>

#include "analysis/catalog.h"
#include "analysis/check.h"
#include "analysis/program.h"
#include "analysis/prototypes.h"
#include "analysis/report.h"
#include "base/file.h"
#include "base/toml.h"
#include "nasm/overlay.h"
#include "server/autodetect.h"
#include "server/documentation.h"
#include "server/protocol.h"
#include "toolchain/cmake_build.h"
#include "toolchain/dos_build.h"
#include "toolchain/new_project.h"
#include "toolchain/toolset.h"

static const char SUPPRESS_FILE[] = ".asmdbg\\suppress.toml";
static const char RUN_FILE[] = ".asmdbg/run.toml";
static const char ONLY_C_NOTE[] =
    "projeto so em C (sem .asm): compila e depura; a analise estatica nao se aplica (as regras "
    "leem o assembly)";

static int compare_str(Str a, Str b) {
    int order = memcmp(a.data, b.data, a.length < b.length ? a.length : b.length);
    return order != 0 ? order : (a.length > b.length) - (a.length < b.length);
}

/* ------------------------------------------------------------------ the toolchain */

Str workspace_toolchain_nasm([[maybe_unused]] Server *server, Arena *arena) {
    Toolset toolset;
    toolset_resolve(arena, &toolset);
    toolset_put_on_path(arena, &toolset);
    return toolset.paths[TOOL_NASM];
}

bool workspace_units(Server *server, Arena *arena, Vec *units, Error *error) {
    Str nasm = workspace_toolchain_nasm(server, arena);
    NasmProjectSources sources = project_sources(&server->project, nasm);
    return nasm_load_units(arena, &sources, units, error);
}

/* ------------------------------------------------------------------ run settings */

Vec workspace_run_arguments(const Server *server) {
    if (server->arguments.count > 0 || !server->has_project) {
        return server->arguments;
    }
    return server->project.args;
}

Str workspace_run_folder(const Server *server) {
    return server->has_project ? server->project.workdir : (Str){ 0 };
}

static Str toml_string(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append_char(&out, '"');
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] == '\\' || text.data[i] == '"') {
            str_builder_append_char(&out, '\\');
        }
        str_builder_append_char(&out, text.data[i]);
    }
    str_builder_append_char(&out, '"');
    return str_builder_result(&out);
}

static bool make_asmdbg_folder(Arena *arena, Str root, Error *error) {
    return file_make_folder(file_join(arena, root, STR_LIT(".asmdbg")), error);
}

static bool write_local_run(Arena *arena, Str root, const Vec *arguments, Str workdir,
                            Str build_type, Error *error) {
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append(&text, STR_LIT(
        "# Execucao do programa pela UI do asmdbg (argumentos e pasta de trabalho).\n"
        "# Vale por cima de args/workdir do asmdbg.toml; workdir relativo a raiz do projeto.\n"
        "args = ["));
    for (size_t i = 0; i < arguments->count; i++) {
        if (i > 0) {
            str_builder_append(&text, STR_LIT(", "));
        }
        str_builder_append(&text, toml_string(arena, *(Str *)vec_at(arguments, i)));
    }
    str_builder_append(&text, STR_LIT("]\n"));
    if (workdir.length > 0) {
        str_builder_append_format(&text, "workdir = %.*s\n", STR_PRINT(toml_string(arena, workdir)));
    }
    if (build_type.length > 0 && !str_equal(build_type, STR_LIT("Debug"))) {
        str_builder_append_format(&text, "build_type = %.*s  # Debug | Release (pasta de build por "
                                  "configuracao)\n", STR_PRINT(toml_string(arena, build_type)));
    }
    return make_asmdbg_folder(arena, root, error)
           && file_write_all(file_join(arena, root, STR_LIT(".asmdbg\\run.toml")),
                             str_builder_result(&text), error);
}

/* The tree of a TOML file of .asmdbg/, or nullptr when it does not exist or is invalid. */
static const Value *read_local_file(Arena *arena, Str root, Str name) {
    Str path = file_join(arena, root, name);
    Str text;
    Value *tree;
    Error error;
    if (!file_exists(path) || !file_read_all(arena, path, &text, &error)
        || !toml_parse(arena, text, &tree, &error)) {
        return nullptr;
    }
    return tree;
}

/* ------------------------------------------------------------------ open and reload */

typedef struct {
    Str config;
    Str root;
    Str program;
    Str folder;
} OpenRequest;

/* Reads the project of `request` into the server (replacing the current one); the program
   it names goes to `program`. */
static bool load_project(Server *server, const OpenRequest *request, Vec *notes, Str *program,
                         Error *error) {
    Arena arena;
    arena_init(&arena, 1024 * 1024);
    Project project;
    bool has_project = false;
    Str config = request->config;
    Str root = request->root;
    *program = request->program;
    if (request->folder.length > 0 && config.length == 0) {
        AutodetectResult found;
        if (!autodetect_folder(&arena, request->folder, &found, error)) {
            arena_free(&arena);
            return false;
        }
        config = found.config;
        root = found.root;
        if (program->length == 0) {
            *program = found.program;
        }
        for (size_t i = 0; i < found.notes.count; i++) {
            *(Str *)vec_push(notes) = *(Str *)vec_at(&found.notes, i);
        }
        if (config.length == 0) {
            project = found.project;
            has_project = true;
        }
    }
    if (config.length > 0) {
        if (!project_load(&arena, config, root, &project, error)) {
            arena_free(&arena);
            return false;
        }
        has_project = true;
    }
    if (program->length == 0 && has_project) {
        *program = project.program;
    }
    *program = str_copy(&server->arena, *program);
    if (server->has_project) {
        if (server->has_gdb || server->has_dos) {
            *(Arena *)vec_push(&server->retired_projects) = server->project_arena;
        } else {
            arena_free(&server->project_arena);
        }
    }
    server->has_project = has_project;
    server->project_arena = arena;
    server->project = has_project ? project : (Project){ 0 };
    server->has_navigation = false;
    if (!has_project) {
        arena_free(&server->project_arena);
    }
    return true;
}

typedef struct {
    Str file;
    int line;
    Str name;
} FunctionPlace;

static int compare_functions(const void *a, const void *b) {
    const FunctionPlace *x = a;
    const FunctionPlace *y = b;
    int order = compare_str(x->file, y->file);
    return order != 0 ? order : (x->line > y->line) - (x->line < y->line);
}

/* The functions the project's C sources define (phase C10a), read by the same reader of C
   declarations that gives the analysis its prototypes. */
static Vec defined_c_functions(Arena *arena, const Project *project) {
    Vec places;
    vec_init(&places, arena, sizeof(FunctionPlace));
    Prototypes prototypes;
    prototypes_init(&prototypes, arena, true);
    Vec none;
    vec_init(&none, arena, sizeof(Str));
    prototypes_load(&prototypes, &project->c_sources, &none, &none);
    for (size_t i = 0; i < prototypes.functions.entries.count; i++) {
        const MapEntry *entry = vec_at(&prototypes.functions.entries, i);
        const CFunction *function = entry->value;
        if (function->is_defined) {
            *(FunctionPlace *)vec_push(&places) = (FunctionPlace){
                file_full_path(arena, function->file), function->line, function->name };
        }
    }
    return places;
}

static Value *project_info(Server *server, Arena *arena, const Vec *notes) {
    Value *info = value_new_object(arena);
    protocol_set(info, "notes", protocol_string_array(arena, notes));
    const Project *project = server_project(server);
    Value *files = value_new_array(arena);
    Value *functions = value_new_array(arena);
    if (project != nullptr && project_is_dos(project)) {
        protocol_set_string(info, arena, "target",
                            project->target == PROJECT_DOS_EXE ? STR_LIT("exe") : STR_LIT("com"));
        Str output = toolchain_dos_output(arena, project);
        protocol_set_string_or_null(info, arena, "output", output);
        /* A DOS program runs on asmdbg's emulator; the program is what the build writes. */
        server->program = str_copy(&server->arena, output);
    }
    if (project != nullptr) {
        Vec units;
        Error error;
        if (!workspace_units(server, arena, &units, &error)) {
            /* No NASM yet (tools not downloaded): the project opens with its sources listed. */
            Vec all_notes = *notes;
            Value *note_list = protocol_string_array(arena, &all_notes);
            value_array_push(note_list, value_new_string(arena, str_copy(arena, str_from_cstr(error.message))));
            protocol_set(info, "notes", note_list);
            for (size_t i = 0; i < project->sources.count; i++) {
                value_array_push(files, value_new_string(arena, *(Str *)vec_at(&project->sources, i)));
            }
            for (size_t i = 0; i < project->c_sources.count; i++) {
                value_array_push(files, value_new_string(arena, *(Str *)vec_at(&project->c_sources, i)));
            }
            protocol_set_string(info, arena, "root", project->root);
            protocol_set_string_or_null(info, arena, "program", server->program);
            protocol_set(info, "files", files);
            protocol_set(info, "functions", functions);
            return info;
        }
        if (units.count == 0) {
            /* Only C (phase C9): it builds and debugs; the rules read assembly. */
            value_array_push(value_object_get(info, STR_LIT("notes")),
                             value_new_string(arena, STR_LIT(ONLY_C_NOTE)));
        }
        Vec tables;
        vec_init(&tables, arena, sizeof(NasmSymbolTable));
        Vec seen;
        vec_init(&seen, arena, sizeof(Str));
        for (size_t u = 0; u < units.count; u++) {
            NasmSymbolTable *table = vec_push(&tables);
            if (!nasm_load_unit(arena, vec_at(&units, u), table, &error)) {
                tables.count -= 1;
                continue;
            }
            const Vec *scanned = &table->preprocessed->scan.files;
            for (size_t f = 0; f < scanned->count; f++) {
                Str path = file_full_path(arena, *(Str *)vec_at(scanned, f));
                bool is_known = false;
                for (size_t s = 0; s < seen.count && !is_known; s++) {
                    is_known = str_equal(*(Str *)vec_at(&seen, s), path);
                }
                if (!is_known) {
                    *(Str *)vec_push(&seen) = path;
                    value_array_push(files, value_new_string(arena, path));
                }
            }
        }
        for (size_t i = 0; i < project->c_sources.count; i++) {
            Str source = *(Str *)vec_at(&project->c_sources, i);
            bool is_known = false;
            for (size_t s = 0; s < seen.count && !is_known; s++) {
                is_known = str_equal(*(Str *)vec_at(&seen, s), source);
            }
            if (!is_known) {
                value_array_push(files, value_new_string(arena, source));
            }
        }
        Program program;
        program_init(&program, arena, project, &tables);
        Vec c_functions = defined_c_functions(arena, project);
        size_t count = program.functions.count + c_functions.count;
        FunctionPlace *places = arena_alloc(arena, (count + 1) * sizeof *places);
        for (size_t i = 0; i < program.functions.count; i++) {
            const Function *function = *(const Function **)vec_at(&program.functions, i);
            places[i] = (FunctionPlace){ function->site.file, function->site.line, function->name };
        }
        for (size_t i = 0; i < c_functions.count; i++) {
            places[program.functions.count + i] = *(FunctionPlace *)vec_at(&c_functions, i);
        }
        qsort(places, count, sizeof *places, compare_functions);
        for (size_t i = 0; i < count; i++) {
            Value *function = value_new_object(arena);
            protocol_set_string(function, arena, "name", places[i].name);
            protocol_set_string(function, arena, "file", places[i].file);
            protocol_set_integer(function, arena, "line", places[i].line);
            value_array_push(functions, function);
        }
    }
    protocol_set_string_or_null(info, arena, "root", project != nullptr ? project->root : (Str){ 0 });
    protocol_set_string_or_null(info, arena, "program", server->program);
    protocol_set(info, "files", files);
    protocol_set(info, "functions", functions);
    return info;
}

static Str kept(Server *server, Str text) {
    return str_copy(&server->arena, text);
}

bool workspace_open(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error) {
    server_close_session(server);
    OpenRequest request = {
        .config = kept(server, protocol_optional_string(args, "config", (Str){ 0 })),
        .root = kept(server, protocol_optional_string(args, "root", (Str){ 0 })),
        .program = kept(server, protocol_optional_string(args, "program", (Str){ 0 })),
        .folder = kept(server, protocol_optional_string(args, "folder", (Str){ 0 })),
    };
    server->has_opened = true;
    server->opened_config = request.config;
    server->opened_root = request.root;
    server->opened_program = request.program;
    server->opened_folder = request.folder;
    Vec notes;
    vec_init(&notes, arena, sizeof(Str));
    Str program;
    mutex_lock(&server->state_lock);
    bool is_loaded = load_project(server, &request, &notes, &program, error);
    mutex_unlock(&server->state_lock);
    if (!is_loaded) {
        return false;
    }
    server->program = program.length > 0 ? kept(server, file_full_path(arena, program)) : (Str){ 0 };
    Vec arguments = protocol_string_list(arena, args, "args");
    vec_init(&server->arguments, &server->arena, sizeof(Str));
    for (size_t i = 0; i < arguments.count; i++) {
        *(Str *)vec_push(&server->arguments) = kept(server, *(Str *)vec_at(&arguments, i));
    }
    server->breakpoints.count = 0;
    server->dos_watches.count = 0;
    server->dos_int_breaks.count = 0;
    *result = project_info(server, arena, &notes);
    return true;
}

bool workspace_reload(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                      Value **result, Error *error) {
    if (!server->has_opened) {
        error_set(error, "nenhum projeto aberto");
        return false;
    }
    OpenRequest request = { server->opened_config, server->opened_root, server->opened_program,
                            server->opened_folder };
    Vec notes;
    vec_init(&notes, arena, sizeof(Str));
    Str program;
    mutex_lock(&server->state_lock);
    bool is_loaded = load_project(server, &request, &notes, &program, error);
    mutex_unlock(&server->state_lock);
    if (!is_loaded) {
        return false;
    }
    if (server->program.length == 0 && program.length > 0) {
        server->program = kept(server, file_full_path(arena, program));
    }
    *result = project_info(server, arena, &notes);
    return true;
}

bool workspace_set_program(Server *server, Arena *arena, const Value *args, Value **result,
                           Error *error) {
    Str program;
    if (!protocol_string(args, "program", &program, error)) {
        return false;
    }
    server_close_session(server);
    server->program = kept(server, file_full_path(arena, program));
    *result = value_new_object(arena);
    protocol_set_string(*result, arena, "program", server->program);
    return true;
}

/* ------------------------------------------------------------------ analysis */

static bool has_id(Arena *arena, Str ids, Str id) {
    Vec split = project_split_ids(arena, ids);
    for (size_t i = 0; i < split.count; i++) {
        if (str_equal(*(Str *)vec_at(&split, i), id)) {
            return true;
        }
    }
    return false;
}

static Str suppression_ids(const Vec *table, Str key) {
    for (size_t i = 0; i < table->count; i++) {
        const ProjectSuppression *entry = vec_at(table, i);
        if (str_equal(entry->key, key)) {
            return entry->ids;
        }
    }
    return (Str){ 0 };
}

static bool run_check(Server *server, Arena *arena, const NasmOverlay *overlay, Value **result,
                      Error *error) {
    if (!server->has_project) {
        error_set(error, "abra um projeto (asmdbg.toml ou pasta) para analisar");
        return false;
    }
    Project project = server->project;
    project.overlay = overlay;
    Toolset toolset;
    toolset_resolve(arena, &toolset);
    toolset_put_on_path(arena, &toolset);
    CCompiler c_compiler = { toolset.paths[TOOL_GCC], &server->c_compiler_cache };
    Vec findings;
    if (!check_project(arena, &project, toolset.paths[TOOL_NASM], &c_compiler, true, &findings,
                       error)) {
        return false;
    }
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < findings.count; i++) {
        const Finding *finding = *(const Finding **)vec_at(&findings, i);
        Value *item = report_finding_value(arena, finding);
        Str path = file_full_path(arena, file_join(arena, project.root, finding->location.file));
        protocol_set_string(item, arena, "path", path);
        protocol_set_string_or_null(item, arena, "suppressed", finding->suppressed);
        bool is_local = finding->suppressed.length > 0
                        && has_id(arena, suppression_ids(&project.suppress_local, finding->suppressed),
                                  str_from_cstr(finding->rule->id));
        protocol_set_bool(item, arena, "suppressed_local", is_local);
        value_array_push(list, item);
    }
    *result = value_new_object(arena);
    protocol_set(*result, "findings", list);
    protocol_set_string(*result, arena, "suppress_file", file_join(arena, project.root, STR_LIT(SUPPRESS_FILE)));
    return true;
}

bool workspace_check(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error) {
    NasmOverlay overlay;
    nasm_overlay_init(&overlay, arena);
    const Value *texts = protocol_value(args, "texts");
    for (size_t i = 0; texts != nullptr && texts->kind == VALUE_OBJECT && i < texts->members.count; i++) {
        const ValueMember *member = vec_at(&texts->members, i);
        if (member->value->kind == VALUE_STRING) {
            nasm_overlay_put(&overlay, member->key, member->value->string);
        }
    }
    mutex_lock(&server->state_lock);
    bool is_done = run_check(server, arena, &overlay, result, error);
    mutex_unlock(&server->state_lock);
    return is_done;
}

typedef struct {
    Str key;
    Vec ids;                    /* Str */
} LocalSuppression;

static bool write_local_suppress(Arena *arena, Str root, const Vec *table, Error *error) {
    StrBuilder text;
    str_builder_init(&text, arena);
    str_builder_append(&text, STR_LIT(
        "# Supressoes feitas pelo asmdbg (Achados > clique direito > Suprimir).\n"
        "# Mesmo formato do [suppress] do asmdbg.toml: \"arquivo:alvo\" = \"ID[,ID]\".\n"
        "\n[suppress]\n"));
    for (size_t i = 0; i < table->count; i++) {
        const ProjectSuppression *entry = vec_at(table, i);
        str_builder_append_format(&text, "%.*s = %.*s\n", STR_PRINT(toml_string(arena, entry->key)),
                                  STR_PRINT(toml_string(arena, entry->ids)));
    }
    return make_asmdbg_folder(arena, root, error)
           && file_write_all(file_join(arena, root, STR_LIT(SUPPRESS_FILE)), str_builder_result(&text), error);
}

static int compare_suppressions(const void *a, const void *b) {
    return compare_str(((const ProjectSuppression *)a)->key, ((const ProjectSuppression *)b)->key);
}

/* The [suppress] tables joined: one key gathers the IDs of both, each once. */
static Vec merge_suppressions(Arena *arena, const Vec *first, const Vec *second) {
    Vec keys;                   /* LocalSuppression */
    vec_init(&keys, arena, sizeof(LocalSuppression));
    const Vec *tables[] = { first, second };
    for (size_t t = 0; t < 2; t++) {
        for (size_t i = 0; i < tables[t]->count; i++) {
            const ProjectSuppression *entry = vec_at(tables[t], i);
            LocalSuppression *merged = nullptr;
            for (size_t k = 0; k < keys.count && merged == nullptr; k++) {
                LocalSuppression *candidate = vec_at(&keys, k);
                merged = str_equal(candidate->key, entry->key) ? candidate : nullptr;
            }
            if (merged == nullptr) {
                merged = vec_push(&keys);
                merged->key = entry->key;
                vec_init(&merged->ids, arena, sizeof(Str));
            }
            Vec ids = project_split_ids(arena, entry->ids);
            for (size_t d = 0; d < ids.count; d++) {
                Str id = *(Str *)vec_at(&ids, d);
                bool is_known = false;
                for (size_t m = 0; m < merged->ids.count && !is_known; m++) {
                    is_known = str_equal(*(Str *)vec_at(&merged->ids, m), id);
                }
                if (!is_known) {
                    *(Str *)vec_push(&merged->ids) = id;
                }
            }
        }
    }
    Vec out;
    vec_init(&out, arena, sizeof(ProjectSuppression));
    for (size_t k = 0; k < keys.count; k++) {
        const LocalSuppression *merged = vec_at(&keys, k);
        if (merged->ids.count == 0) {
            continue;
        }
        StrBuilder ids;
        str_builder_init(&ids, arena);
        for (size_t d = 0; d < merged->ids.count; d++) {
            if (d > 0) {
                str_builder_append_char(&ids, ',');
            }
            str_builder_append(&ids, *(Str *)vec_at(&merged->ids, d));
        }
        *(ProjectSuppression *)vec_push(&out) = (ProjectSuppression){ merged->key, str_builder_result(&ids) };
    }
    return out;
}

static bool change_suppression(Server *server, Arena *arena, Str key, Str rule, bool remove,
                               Error *error) {
    if (!server->has_project) {
        error_set(error, "abra um projeto para suprimir achados");
        return false;
    }
    size_t colon;
    if (!str_find(key, STR_LIT(":"), &colon)) {
        error_set(error, "chave de supressao invalida '%.*s': use \"arquivo:alvo\"", STR_PRINT(key));
        return false;
    }
    if (catalog_find(rule) == nullptr) {
        error_set(error, "ID desconhecido: %.*s", STR_PRINT(rule));
        return false;
    }
    Project *project = &server->project;
    Arena *keep = &server->project_arena;
    Vec local;                  /* ProjectSuppression, as the file has them */
    vec_init(&local, keep, sizeof(ProjectSuppression));
    const Value *file = read_local_file(arena, project->root, STR_LIT(SUPPRESS_FILE));
    const Value *table = file != nullptr ? value_object_get(file, STR_LIT("suppress")) : nullptr;
    for (size_t i = 0; table != nullptr && table->kind == VALUE_OBJECT && i < table->members.count; i++) {
        const ValueMember *member = vec_at(&table->members, i);
        if (member->value->kind == VALUE_STRING) {
            *(ProjectSuppression *)vec_push(&local) = (ProjectSuppression){
                str_copy(keep, member->key), str_copy(keep, member->value->string) };
        }
    }
    ProjectSuppression *entry = nullptr;
    for (size_t i = 0; i < local.count && entry == nullptr; i++) {
        ProjectSuppression *candidate = vec_at(&local, i);
        entry = str_equal(candidate->key, key) ? candidate : nullptr;
    }
    if (entry == nullptr) {
        entry = vec_push(&local);
        *entry = (ProjectSuppression){ str_copy(keep, key), (Str){ 0 } };
    }
    Vec ids = project_split_ids(keep, entry->ids);
    size_t found = ids.count;
    for (size_t i = 0; i < ids.count && found == ids.count; i++) {
        found = str_equal(*(Str *)vec_at(&ids, i), rule) ? i : found;
    }
    if (remove) {
        if (found == ids.count) {
            if (has_id(arena, suppression_ids(&project->suppress_config, key), rule)) {
                error_set(error, "a supressao %.*s = %.*s esta no asmdbg.toml; remova-a editando "
                          "esse arquivo", STR_PRINT(key), STR_PRINT(rule));
            } else {
                error_set(error, "nao ha supressao %.*s = %.*s", STR_PRINT(key), STR_PRINT(rule));
            }
            return false;
        }
        Str *items = ids.items;
        memmove(items + found, items + found + 1, (ids.count - found - 1) * sizeof(Str));
        ids.count -= 1;
    } else if (found == ids.count) {
        *(Str *)vec_push(&ids) = str_copy(keep, rule);
    }
    StrBuilder joined;
    str_builder_init(&joined, keep);
    for (size_t i = 0; i < ids.count; i++) {
        if (i > 0) {
            str_builder_append_char(&joined, ',');
        }
        str_builder_append(&joined, *(Str *)vec_at(&ids, i));
    }
    entry->ids = str_builder_result(&joined);
    Vec written;
    vec_init(&written, keep, sizeof(ProjectSuppression));
    for (size_t i = 0; i < local.count; i++) {
        const ProjectSuppression *item = vec_at(&local, i);
        if (item->ids.length > 0) {
            *(ProjectSuppression *)vec_push(&written) = *item;
        }
    }
    Vec sorted = written;
    ProjectSuppression *copy = arena_alloc(arena, (written.count + 1) * sizeof *copy);
    memcpy(copy, written.items, written.count * sizeof *copy);
    qsort(copy, written.count, sizeof *copy, compare_suppressions);
    sorted.items = copy;
    if (!write_local_suppress(arena, project->root, &sorted, error)) {
        return false;
    }
    project->suppress_local = written;
    project->suppress = merge_suppressions(keep, &project->suppress_config, &written);
    return true;
}

bool workspace_suppress(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error) {
    Str key;
    Str rule;
    if (!protocol_string(args, "key", &key, error) || !protocol_string(args, "rule", &rule, error)) {
        return false;
    }
    bool remove = protocol_optional_bool(args, "remove", false);
    mutex_lock(&server->state_lock);
    bool is_done = change_suppression(server, arena, key, rule, remove, error)
                   && run_check(server, arena, nullptr, result, error);
    mutex_unlock(&server->state_lock);
    return is_done;
}

/* ------------------------------------------------------------------ sources */

static int compare_ints(const void *a, const void *b) {
    int x = *(const int *)a;
    int y = *(const int *)b;
    return (x > y) - (x < y);
}

/* The lines of `path` that have an instruction, from the units' statements. */
static Vec static_code_lines(Server *server, Arena *arena, Str path) {
    Vec lines;
    vec_init(&lines, arena, sizeof(int));
    Vec units;
    Error error;
    if (!workspace_units(server, arena, &units, &error)) {
        return lines;
    }
    for (size_t u = 0; u < units.count; u++) {
        NasmSymbolTable table;
        if (!nasm_load_unit(arena, vec_at(&units, u), &table, &error)) {
            continue;
        }
        for (size_t s = 0; s < table.statements.count; s++) {
            const NasmStatement *statement = vec_at(&table.statements, s);
            const NasmLine *line = statement->line;
            if (statement->op.kind != NASM_OP_INSTRUCTION || !file_same_path(line->site.file, path)) {
                continue;
            }
            bool is_known = false;
            for (size_t i = 0; i < lines.count && !is_known; i++) {
                is_known = *(int *)vec_at(&lines, i) == line->site.line;
            }
            if (!is_known) {
                *(int *)vec_push(&lines) = line->site.line;
            }
        }
    }
    return lines;
}

static Vec mapped_code_lines(Arena *arena, const NasmSourceMap *map, Str path) {
    Vec lines;
    vec_init(&lines, arena, sizeof(int));
    Vec found = nasm_srcmap_lines_of(arena, map, path);
    for (size_t i = 0; i < found.count; i++) {
        const NasmLineAddresses *entry = vec_at(&found, i);
        if (entry->addresses.count > 0) {
            *(int *)vec_push(&lines) = entry->line;
        }
    }
    return lines;
}

bool workspace_source(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error) {
    Str path;
    if (!protocol_string(args, "path", &path, error)) {
        return false;
    }
    Str full = file_full_path(arena, path);
    Str text;
    if (!file_read_all(arena, path, &text, error)) {
        return false;
    }
    Vec lines;
    if (server->has_gdb && server->gdb.source_map != nullptr) {
        lines = mapped_code_lines(arena, &server->gdb.source_map->map, full);
    } else if (server->has_dos && server->dos.source_map != nullptr) {
        lines = mapped_code_lines(arena, server->dos.source_map, full);
    } else if (server->has_project) {
        mutex_lock(&server->state_lock);
        lines = static_code_lines(server, arena, full);
        mutex_unlock(&server->state_lock);
    } else {
        vec_init(&lines, arena, sizeof(int));
    }
    qsort(lines.items, lines.count, sizeof(int), compare_ints);
    *result = value_new_object(arena);
    protocol_set_string(*result, arena, "path", full);
    protocol_set_string(*result, arena, "text", text);
    Value *code_lines = value_new_array(arena);
    for (size_t i = 0; i < lines.count; i++) {
        value_array_push(code_lines, value_new_integer(arena, *(int *)vec_at(&lines, i)));
    }
    protocol_set(*result, "code_lines", code_lines);
    return true;
}

/* ------------------------------------------------------------------ run settings */

static bool save_run_settings(Server *server, Arena *arena, const Vec *arguments, Str workdir,
                              Error *error) {
    if (!server->has_project) {
        error_set(error, "abra um projeto (pasta ou asmdbg.toml) para salvar argumentos");
        return false;
    }
    Project *project = &server->project;
    Arena *keep = &server->project_arena;
    Str root = project->root;
    Str folder = str_trim(workdir);
    if (folder.length > 0) {
        Str full = file_is_absolute(folder) ? folder : file_join(arena, root, folder);
        if (!file_is_folder(full)) {
            error_set(error, "pasta de trabalho nao existe: %.*s", STR_PRINT(full));
            return false;
        }
        folder = file_relative_path(arena, full, root);
    }
    if (!write_local_run(arena, root, arguments, folder, project->build_type, error)) {
        return false;
    }
    vec_init(&project->args, keep, sizeof(Str));
    for (size_t i = 0; i < arguments->count; i++) {
        *(Str *)vec_push(&project->args) = str_copy(keep, *(Str *)vec_at(arguments, i));
    }
    project->workdir = folder.length > 0 ? str_copy(keep, file_full_path(arena, file_join(arena, root, folder)))
                                         : (Str){ 0 };
    server->arguments.count = 0;
    /* The next run uses the new values: the worker opens a new session then. */
    server->is_session_stale = true;
    return true;
}

bool workspace_run_settings(Server *server, Arena *arena, const Value *args, Value **result,
                            Error *error) {
    mutex_lock(&server->state_lock);
    bool is_done = true;
    if (protocol_optional_bool(args, "save", false)) {
        Vec arguments = protocol_string_list(arena, args, "args");
        is_done = save_run_settings(server, arena, &arguments,
                                    protocol_optional_string(args, "workdir", (Str){ 0 }), error);
    }
    if (is_done) {
        Str folder = workspace_run_folder(server);
        Str effective = folder.length > 0       ? folder
                        : server->program.length > 0 ? file_folder_of(server->program)
                                                     : (Str){ 0 };
        Vec arguments = workspace_run_arguments(server);
        *result = value_new_object(arena);
        protocol_set(*result, "args", protocol_string_array(arena, &arguments));
        protocol_set_string(*result, arena, "workdir", folder);
        protocol_set_string(*result, arena, "effective_cwd", effective);
        protocol_set_string(*result, arena, "file", STR_LIT(RUN_FILE));
    }
    mutex_unlock(&server->state_lock);
    return is_done;
}

bool workspace_build_type(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error) {
    Str build_type;
    if (!protocol_string(args, "build_type", &build_type, error)) {
        return false;
    }
    if (!str_equal(build_type, STR_LIT("Debug")) && !str_equal(build_type, STR_LIT("Release"))) {
        error_set(error, "use Debug ou Release");
        return false;
    }
    mutex_lock(&server->state_lock);
    bool is_done = server->has_project;
    if (!is_done) {
        error_set(error, "abra um projeto");
    } else {
        Project *project = &server->project;
        const Value *current = read_local_file(arena, project->root, STR_LIT(".asmdbg\\run.toml"));
        const Value *saved_args = current != nullptr ? value_object_get(current, STR_LIT("args")) : nullptr;
        const Value *saved_folder = current != nullptr ? value_object_get(current, STR_LIT("workdir")) : nullptr;
        Vec arguments = project->args;
        if (saved_args != nullptr && saved_args->kind == VALUE_ARRAY) {
            vec_init(&arguments, arena, sizeof(Str));
            for (size_t i = 0; i < saved_args->items.count; i++) {
                const Value *item = value_array_at(saved_args, i);
                if (item->kind == VALUE_STRING) {
                    *(Str *)vec_push(&arguments) = item->string;
                }
            }
        }
        Str folder = saved_folder != nullptr && saved_folder->kind == VALUE_STRING ? saved_folder->string
                                                                                    : (Str){ 0 };
        is_done = write_local_run(arena, project->root, &arguments, folder, build_type, error);
        if (is_done) {
            project->build_type = str_copy(&server->project_arena, build_type);
        }
    }
    mutex_unlock(&server->state_lock);
    return is_done && workspace_tools_status(server, arena, nullptr, result, error);
}

/* ------------------------------------------------------------------ the toolchain */

bool workspace_tools_status(Server *server, Arena *arena, const Value *args, Value **result,
                            [[maybe_unused]] Error *error) {
    mutex_lock(&server->state_lock);
    Str root = protocol_optional_string(args, "root", server->has_project ? server->project.root
                                                                          : (Str){ 0 });
    Str build_type = protocol_optional_string(args, "build_type",
                                              server->has_project ? server->project.build_type
                                                                  : STR_LIT("Debug"));
    root = str_copy(arena, root);
    build_type = str_copy(arena, build_type);
    mutex_unlock(&server->state_lock);

    Toolset toolset;
    toolset_resolve(arena, &toolset);
    Value *status = toolset_status(arena, &toolset);
    StrBuilder prefix;
    str_builder_init(&prefix, arena);
    for (size_t i = 0; i < toolset.bin_dirs.count; i++) {
        str_builder_append(&prefix, i > 0 ? STR_LIT(";") : STR_LIT(""));
        str_builder_append(&prefix, *(Str *)vec_at(&toolset.bin_dirs, i));
    }
    protocol_set_string(status, arena, "path_prefix", str_builder_result(&prefix));
    protocol_set_string_or_null(status, arena, "cmake", toolset.paths[TOOL_CMAKE]);
    if (root.length > 0) {
        Value *project = value_new_object(arena);
        bool has_cmake = cmake_has_lists(arena, root);
        protocol_set_string(project, arena, "root", root);
        protocol_set_bool(project, arena, "has_cmake", has_cmake);
        protocol_set_string(project, arena, "build_type", build_type);
        if (has_cmake && toolset_is_ready(&toolset)) {
            bool is_configured;
            Str folder = cmake_build_folder(arena, root, &toolset, build_type, &is_configured);
            protocol_set_string(project, arena, "build_dir", folder);
            protocol_set_bool(project, arena, "configured", is_configured);
        }
        protocol_set(status, "project", project);
    }
    *result = status;
    return true;
}

/* ------------------------------------------------------------------ new project */

bool workspace_new_project([[maybe_unused]] Server *server, Arena *arena, const Value *args,
                           Value **result, Error *error) {
    Str name;
    Str location;
    if (!protocol_string(args, "name", &name, error)
        || !protocol_string(args, "location", &location, error)) {
        return false;
    }
    if (protocol_value(args, "platforms") == nullptr) {
        error_set(error, "falta o argumento 'platforms'");
        return false;
    }
    NewProjectOptions options = new_project_defaults(name, location);
    options.has_windows = false;
    options.has_linux = false;
    Vec platforms = protocol_string_list(arena, args, "platforms");
    for (size_t i = 0; i < platforms.count; i++) {
        new_project_add_platform(&options, *(Str *)vec_at(&platforms, i));
    }
    Str language = protocol_optional_string(args, "main_lang", STR_LIT("asm"));
    options.language = new_project_main_from_text(language);
    options.kind = new_project_kind_from_text(protocol_optional_string(args, "kind",
                                                                       STR_LIT("cli")));
    options.has_wrapper = protocol_optional_bool(args, "wrapper", false);
    options.has_sample = protocol_optional_bool(args, "sample", true);
    options.has_git = protocol_optional_bool(args, "git", false);
    options.has_settings = protocol_optional_bool(args, "toml", true);
    options.has_platform_inc = protocol_optional_bool(args, "platform_inc", false);

    NewProjectResult created;
    if (!new_project_create(arena, &options, &created, error)) {
        return false;
    }
    Value *answer = value_new_object(arena);
    protocol_set_string(answer, arena, "root", created.root);
    protocol_set(answer, "files", protocol_string_array(arena, &created.files));
    protocol_set_string(answer, arena, "main", created.main);
    protocol_set(answer, "notes", protocol_string_array(arena, &created.notes));
    *result = answer;
    return true;
}

/* ------------------------------------------------------------------ navigation */

static Vec sources_key(Arena *arena, const Project *project) {
    Vec key;
    vec_init(&key, arena, sizeof(Str));
    for (size_t i = 0; i < project->sources.count; i++) {
        *(Str *)vec_push(&key) = str_copy(arena, *(Str *)vec_at(&project->sources, i));
    }
    *(Str *)vec_push(&key) = STR_LIT("|");
    for (size_t i = 0; i < project->c_sources.count; i++) {
        *(Str *)vec_push(&key) = str_copy(arena, *(Str *)vec_at(&project->c_sources, i));
    }
    return key;
}

static bool same_sources(const Vec *a, const Vec *b) {
    if (a->count != b->count) {
        return false;
    }
    for (size_t i = 0; i < a->count; i++) {
        if (!str_equal(*(Str *)vec_at(a, i), *(Str *)vec_at(b, i))) {
            return false;
        }
    }
    return true;
}

/* The navigation index, built again when a file of the project changed. Under state_lock. */
static bool navigation_index(Server *server, Arena *arena, const NavIndex **index, Error *error) {
    if (!server->has_project) {
        error_set(error, "abra um projeto para navegar");
        return false;
    }
    Vec key = sources_key(arena, &server->project);
    if (server->has_navigation && !navigate_is_stale(&server->navigation)
        && same_sources(&key, &server->navigation_sources)) {
        *index = &server->navigation;
        return true;
    }
    Arena built;
    arena_init(&built, 4 * 1024 * 1024);
    Vec units;
    if (!workspace_units(server, &built, &units, error)) {
        arena_free(&built);
        return false;
    }
    NasmSymbolTable *tables = arena_alloc(&built, (units.count + 1) * sizeof *tables);
    for (size_t u = 0; u < units.count; u++) {
        if (!nasm_load_unit(&built, vec_at(&units, u), &tables[u], error)) {
            arena_free(&built);
            return false;
        }
    }
    if (server->has_navigation) {
        arena_free(&server->navigation_arena);
    }
    server->navigation_arena = built;
    navigate_build(&server->navigation, &server->navigation_arena, &server->project, tables, units.count);
    server->navigation_sources = sources_key(&server->navigation_arena, &server->project);
    server->has_navigation = true;
    server->has_libraries = false;
    *index = &server->navigation;
    return true;
}

/* file, line and word; `col` (characters on the line) is optional: -1 when not given. */
static bool navigation_place(const Value *args, Str *file, int64_t *line, int64_t *column,
                             Str *word, Error *error) {
    bool has_column;
    if (!protocol_string(args, "file", file, error) || !protocol_integer(args, "line", line, error)
        || !protocol_string(args, "word", word, error)
        || !protocol_optional_integer(args, "col", &has_column, column, error)) {
        return false;
    }
    *column = has_column ? *column : -1;
    return true;
}

bool workspace_definition(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error) {
    Str file;
    int64_t line;
    int64_t column;
    Str word;
    if (!navigation_place(args, &file, &line, &column, &word, error)) {
        return false;
    }
    mutex_lock(&server->state_lock);
    const NavIndex *index;
    bool is_done = navigation_index(server, arena, &index, error);
    if (is_done) {
        *result = navigate_definition(index, arena, file, (int)line, (int)column, word);
    }
    mutex_unlock(&server->state_lock);
    return is_done;
}

bool workspace_references(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error) {
    Str file;
    int64_t line;
    int64_t column;
    Str word;
    if (!navigation_place(args, &file, &line, &column, &word, error)) {
        return false;
    }
    mutex_lock(&server->state_lock);
    const NavIndex *index;
    bool is_done = navigation_index(server, arena, &index, error);
    if (is_done) {
        *result = navigate_references(index, arena, file, (int)line, (int)column, word);
    }
    mutex_unlock(&server->state_lock);
    return is_done;
}

/* ------------------------------------------------------------------ completion */

/* Every file of the index, and the CMakeLists, as one text: which libraries it names. */
static Str project_text(Arena *arena, const NavIndex *index, Str root) {
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t i = 0; i < index->files.count; i++) {
        Str contents;
        Error error;
        if (file_read_all(arena, *(Str *)vec_at(&index->files, i), &contents, &error)) {
            if (text.length > 0) {
                str_builder_append_char(&text, '\n');
            }
            str_builder_append(&text, contents);
        }
    }
    Str cmake = file_join(arena, root, STR_LIT("CMakeLists.txt"));
    Str contents;
    Error error;
    if (file_exists(cmake) && file_read_all(arena, cmake, &contents, &error)) {
        str_builder_append_char(&text, '\n');
        str_builder_append(&text, contents);
    }
    return str_builder_result(&text);
}

/* The index, the catalog (asked once from the documentation) and the project's libraries.
   Under state_lock. */
static bool completion_environment(Server *server, Arena *arena, const NavIndex **index,
                                   Error *error) {
    if (!navigation_index(server, arena, index, error)) {
        return false;
    }
    if (!server->has_catalog) {
        arena_init(&server->catalog_arena, 4 * 1024 * 1024);
        complete_catalog_init(&server->catalog, &server->catalog_arena,
                              documentation_catalog_rows(server, &server->catalog_arena));
        server->has_catalog = true;
    }
    if (!server->has_libraries) {
        Arena scratch;
        arena_init(&scratch, 4 * 1024 * 1024);
        Vec found = complete_libraries_for(&server->catalog, &scratch,
                                           project_text(&scratch, *index, server->project.root));
        vec_init(&server->libraries, &server->navigation_arena, sizeof(Str));
        for (size_t i = 0; i < found.count; i++) {
            *(Str *)vec_push(&server->libraries) = str_copy(&server->navigation_arena, *(Str *)vec_at(&found, i));
        }
        arena_free(&scratch);
        server->has_libraries = true;
    }
    return true;
}

bool workspace_completions(Server *server, Arena *arena, const Value *args, Value **result,
                           Error *error) {
    Str file;
    int64_t line;
    Str text;
    int64_t column;
    if (!protocol_string(args, "file", &file, error) || !protocol_integer(args, "line", &line, error)
        || !protocol_string(args, "text", &text, error) || !protocol_integer(args, "col", &column, error)) {
        return false;
    }
    mutex_lock(&server->state_lock);
    const NavIndex *index;
    bool is_done = completion_environment(server, arena, &index, error);
    if (is_done) {
        *result = complete_items(index, &server->catalog, &server->libraries, arena, file, (int)line,
                                 text, (int)column);
        protocol_set(*result, "libraries", protocol_string_array(arena, &server->libraries));
    }
    mutex_unlock(&server->state_lock);
    return is_done;
}

bool workspace_signature(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error) {
    Str file;
    Str name;
    if (!protocol_string(args, "file", &file, error) || !protocol_string(args, "name", &name, error)) {
        return false;
    }
    mutex_lock(&server->state_lock);
    const NavIndex *index;
    bool is_done = completion_environment(server, arena, &index, error);
    if (is_done) {
        *result = complete_signature(index, &server->catalog, &server->project, arena, name, file);
    }
    mutex_unlock(&server->state_lock);
    return is_done;
}
