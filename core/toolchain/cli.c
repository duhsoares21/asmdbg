/*
 * toolchain/cli.c — the `tools`, `servers`, `rcwrap`, `new`, `tf-nasm`, `tf-gcc` and `timeflow`
 * commands. See cli.h.
 */
#include "toolchain/cli.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/json.h"
#include "base/process.h"
#include "toolchain/dos_build.h"
#include "toolchain/language_servers.h"
#include "toolchain/new_project.h"
#include "toolchain/rc_wrap.h"
#include "toolchain/server_installers.h"
#include "toolchain/timeflow_build.h"

constexpr size_t ARENA_BLOCK = 1024 * 1024;

static void print_line([[maybe_unused]] void *context, Str line) {
    printf("%.*s\n", STR_PRINT(line));
    fflush(stdout);
}

static int fail(const Error *error) {
    fprintf(stderr, "asmdbg: %s\n", error->message);
    return 2;
}

/* ------------------------------------------------------------------ status */

static int show_status(Arena *arena, bool as_json) {
    Toolset toolset;
    toolset_resolve(arena, &toolset);
    bool is_ready = toolset_is_ready(&toolset);
    Value *status = toolset_status(arena, &toolset);
    if (as_json) {
        StrBuilder text;
        str_builder_init(&text, arena);
        json_write(&text, status, 1);
        printf("%.*s\n", STR_PRINT(str_builder_result(&text)));
        return is_ready ? 0 : 1;
    }
    printf("ferramentas do asmdbg em %.*s\n", STR_PRINT(toolset.root));
    for (int tool = 0; tool < TOOL_COUNT; tool++) {
        Str path = toolset.paths[tool];
        Str where = path.length > 0 ? path
                                    : str_format(arena, "falta (pacote %s)",
                                                 toolset.packages[tool]->key);
        printf("  %-6s %.*s\n", toolset_tool_name((ToolId)tool), STR_PRINT(where));
    }
    if (!is_ready) {
        const Value *size = value_object_get(status, STR_LIT("download_size"));
        printf("faltam %.*s: 'asmdbg tools install' baixa %.*s\n",
               STR_PRINT(toolset_missing_text(arena, &toolset)),
               STR_PRINT(toolchain_human_size(arena, (uint64_t)size->integer)));
    }
    return is_ready ? 0 : 1;
}

/* ------------------------------------------------------------------ install */

/* Shows the progress of each package and phase at every 10 %, as print_progress does. */
typedef struct {
    Arena *arena;
    const ToolchainPackage *package;
    ToolchainPhase phase;
    long long last_percent;
} ProgressLines;

static void print_progress(void *context, const ToolchainPackage *package, ToolchainPhase phase,
                           uint64_t done, uint64_t total) {
    ProgressLines *lines = context;
    if (phase == TOOLCHAIN_INSTALLED) {
        printf("[%s] instalado\n", package->key);
        fflush(stdout);
        return;
    }
    if (lines->package != package || lines->phase != phase) {
        lines->package = package;
        lines->phase = phase;
        lines->last_percent = -1;
    }
    uint64_t whole = total > 0 ? total : 1;
    long long percent = (long long)(100 * done / whole);
    long long previous = lines->last_percent;
    /* Python's // rounds down: -1 // 10 is -1, so the first report always shows. */
    long long previous_tens = previous < 0 ? -1 : previous / 10;
    if (percent == previous || (percent / 10 == previous_tens && percent < 100)) {
        return;
    }
    lines->last_percent = percent;
    printf("[%s] %s %lld%% (%.*s de %.*s)\n", package->key,
           phase == TOOLCHAIN_DOWNLOADING ? "baixando" : "extraindo", percent,
           STR_PRINT(toolchain_human_size(lines->arena, done)),
           STR_PRINT(toolchain_human_size(lines->arena, whole)));
    fflush(stdout);
}

/* Installs `keys` of the `count` packages into `root`, printing the progress. */
static int install_packages(Arena *arena, const ToolchainPackage *packages, size_t count,
                            Str root, const Vec *keys) {
    ProgressLines lines = { .arena = arena, .last_percent = -1 };
    ToolchainInstall install = {
        .packages = packages,
        .package_count = count,
        .root = root,
        .progress = print_progress,
        .context = &lines,
    };
    Vec installed;
    Error error;
    if (!toolchain_install(arena, &install, keys, &installed, &error)) {
        return fail(&error);
    }
    StrBuilder done;
    str_builder_init(&done, arena);
    for (size_t i = 0; i < installed.count; i++) {
        str_builder_append(&done, i > 0 ? STR_LIT(", ") : STR_LIT(""));
        str_builder_append(&done, *(Str *)vec_at(&installed, i));
    }
    Str text = installed.count > 0 ? str_builder_result(&done) : STR_LIT("nada (ja estava)");
    printf("instalado: %.*s\n", STR_PRINT(text));
    return 0;
}

static int install(Arena *arena, const Vec *only) {
    Toolset toolset;
    toolset_resolve(arena, &toolset);
    Vec keys = only->count > 0 ? *only : toolset_missing_packages(arena, &toolset);
    if (keys.count == 0) {
        printf("nada a instalar: todas as ferramentas estao presentes\n");
        return 0;
    }
    return install_packages(arena, TOOLCHAIN_PACKAGES, TOOLCHAIN_PACKAGE_COUNT, toolset.root,
                            &keys);
}

/* ------------------------------------------------------------------ configure and build */

typedef struct {
    Str root;
    bool is_release;
    bool is_clean;
} BuildOptions;

/* The project's asmdbg.toml when it describes a DOS program; false otherwise. */
static bool load_dos_project(Arena *arena, Str root, Project *project, bool *is_dos,
                             Error *error) {
    Str settings = file_join(arena, root, STR_LIT("asmdbg.toml"));
    *is_dos = false;
    if (!file_exists(settings)) {
        return true;
    }
    if (!project_load(arena, settings, (Str){ 0 }, project, error)) {
        return false;
    }
    *is_dos = project_is_dos(project);
    return true;
}

static int build_dos(Arena *arena, const Toolset *toolset, const Project *project,
                     bool is_configure, bool clean) {
    if (is_configure) {
        printf("projeto DOS: nao ha configure (o build so roda o nasm e, no .EXE, o linker do "
               "asmdbg)\n");
        return 0;
    }
    Str nasm = toolset->paths[TOOL_NASM];
    if (nasm.length == 0) {
        fprintf(stderr, "asmdbg: falta o NASM: rode 'asmdbg tools install --only nasm'\n");
        return 2;
    }
    int exit_code;
    Error error;
    if (!toolchain_dos_build(arena, project, nasm, clean, print_line, nullptr, &exit_code,
                             &error)) {
        return fail(&error);
    }
    return exit_code == 0 ? 0 : 1;
}

static int configure_or_build(Arena *arena, bool is_configure, const BuildOptions *options) {
    Toolset toolset;
    toolset_resolve(arena, &toolset);
    Str root = file_full_path(arena, options->root);
    Project project;
    bool is_dos;
    Error error;
    if (!load_dos_project(arena, root, &project, &is_dos, &error)) {
        return fail(&error);
    }
    if (is_dos) {
        return build_dos(arena, &toolset, &project, is_configure, options->is_clean);
    }
    CmakeProject cmake = {
        .root = root,
        .build_type = options->is_release ? STR_LIT("Release") : STR_LIT("Debug"),
        .rc_wrapper = process_own_path(arena),
        .output = print_line,
    };
    Str folder;
    bool ok = is_configure ? cmake_configure(arena, &toolset, &cmake, &folder, &error)
                           : cmake_build(arena, &toolset, &cmake, options->is_clean, &folder,
                                         &error);
    if (!ok) {
        return fail(&error);
    }
    printf("pasta de build: %.*s\n", STR_PRINT(folder));
    return 0;
}

/* ------------------------------------------------------------------ arguments */

static bool is_package_key(const char *key) {
    for (size_t i = 0; i < TOOLCHAIN_PACKAGE_COUNT; i++) {
        if (strcmp(TOOLCHAIN_PACKAGES[i].key, key) == 0) {
            return true;
        }
    }
    return false;
}

static int run_tools(Arena *arena, int argc, char **argv) {
    const char *command = argc >= 3 ? argv[2] : "";
    if (strcmp(command, "status") == 0) {
        bool as_json = argc == 4 && strcmp(argv[3], "--json") == 0;
        return argc == 3 || as_json ? show_status(arena, as_json) : -1;
    }
    if (strcmp(command, "install") == 0) {
        Vec only;
        vec_init(&only, arena, sizeof(Str));
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--only") != 0 || i + 1 == argc || !is_package_key(argv[i + 1])) {
                return -1;
            }
            *(Str *)vec_push(&only) = str_from_cstr(argv[++i]);
        }
        return install(arena, &only);
    }
    bool is_configure = strcmp(command, "configure") == 0;
    if (!is_configure && strcmp(command, "build") != 0) {
        return -1;
    }
    BuildOptions options = { .root = STR_LIT(".") };
    bool has_root = false;
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--release") == 0) {
            options.is_release = true;
        } else if (!is_configure && strcmp(argv[i], "--clean") == 0) {
            options.is_clean = true;
        } else if (argv[i][0] != '-' && !has_root) {
            options.root = str_from_cstr(argv[i]);
            has_root = true;
        } else {
            return -1;
        }
    }
    return configure_or_build(arena, is_configure, &options);
}

int toolchain_cli_tools(int argc, char **argv) {
    Arena arena;
    arena_init(&arena, ARENA_BLOCK);
    int status = run_tools(&arena, argc, argv);
    arena_free(&arena);
    return status;
}

/* ------------------------------------------------------------------ language servers */

static int list_servers(Arena *arena, bool as_json) {
    Value *rows = language_servers_status(arena);
    if (as_json) {
        StrBuilder text;
        str_builder_init(&text, arena);
        json_write(&text, rows, 1);
        printf("%.*s\n", STR_PRINT(str_builder_result(&text)));
        return 0;
    }
    for (size_t i = 0; i < rows->items.count; i++) {
        const Value *row = value_array_at(rows, i);
        const Value *path = value_object_get(row, STR_LIT("path"));
        const Value *size = value_object_get(row, STR_LIT("size"));
        const Value *needs = value_object_get(row, STR_LIT("needs"));
        Str where = str_format(arena, "nao instalado (%.*s)",
                               STR_PRINT(toolchain_human_size(arena, (uint64_t)size->integer)));
        if (path->kind == VALUE_STRING) {
            where = path->string;
        } else if (needs != nullptr) {
            where = str_format(arena, "nao instalado (precisa do %.*s)",
                               STR_PRINT(needs->string));
        }
        printf("  %-20.*s %-11.*s %.*s\n",
               STR_PRINT(value_object_get(row, STR_LIT("key"))->string),
               STR_PRINT(value_object_get(row, STR_LIT("version"))->string), STR_PRINT(where));
    }
    return 0;
}

/* Installs a server that comes from a package manager, after the Node.js it may run on. */
static int install_managed(Arena *arena, const ServerInstaller *server) {
    Str root = language_servers_folder(arena);
    if (server_installer_is_installed(arena, server, root)) {
        printf("instalado: nada (ja estava)\n");
        return 0;
    }
    if (server_installer_uses_node(server)) {
        Vec node;
        vec_init(&node, arena, sizeof(Str));
        *(Str *)vec_push(&node) = STR_LIT("node");
        int status = install_packages(arena, LANGUAGE_SERVERS, LANGUAGE_SERVER_COUNT, root,
                                      &node);
        if (status != 0) {
            return status;
        }
    }
    Str title = server_installer_title(arena, server);
    printf("instalando %.*s...\n", STR_PRINT(title));
    fflush(stdout);
    Str output;
    Error error;
    bool ok = server_installer_run(arena, server, root, &output, &error);
    printf("%.*s\n", STR_PRINT(str_trim(output)));
    fflush(stdout);
    if (!ok) {
        return fail(&error);
    }
    if (!server_installer_is_installed(arena, server, root)) {
        error_set(&error, "a instalação de %.*s terminou sem o programa", STR_PRINT(title));
        return fail(&error);
    }
    printf("instalado: %.*s\n", STR_PRINT(title));
    return 0;
}

static int run_servers(Arena *arena, int argc, char **argv) {
    const char *command = argc >= 3 ? argv[2] : "";
    if (strcmp(command, "list") == 0) {
        bool as_json = argc == 4 && strcmp(argv[3], "--json") == 0;
        return argc == 3 || as_json ? list_servers(arena, as_json) : -1;
    }
    if (strcmp(command, "install") != 0 || argc < 4) {
        return -1;
    }
    Vec packages;
    vec_init(&packages, arena, sizeof(Str));
    for (int i = 3; i < argc; i++) {
        if (server_installer_find(str_from_cstr(argv[i])) == nullptr) {
            *(Str *)vec_push(&packages) = str_from_cstr(argv[i]);
        }
    }
    int status = packages.count == 0
                     ? 0
                     : install_packages(arena, LANGUAGE_SERVERS, LANGUAGE_SERVER_COUNT,
                                        language_servers_folder(arena), &packages);
    for (int i = 3; status == 0 && i < argc; i++) {
        const ServerInstaller *server = server_installer_find(str_from_cstr(argv[i]));
        if (server != nullptr) {
            status = install_managed(arena, server);
        }
    }
    return status;
}

int toolchain_cli_servers(int argc, char **argv) {
    Arena arena;
    arena_init(&arena, ARENA_BLOCK);
    int status = run_servers(&arena, argc, argv);
    arena_free(&arena);
    return status;
}

int toolchain_cli_rc_wrap(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "uso: asmdbg rcwrap WINDRES [opcoes] FONTE.rc SAIDA\n");
        return 2;
    }
    Arena arena;
    arena_init(&arena, ARENA_BLOCK);
    size_t count = (size_t)(argc - 2);
    Str *arguments = arena_alloc(&arena, count * sizeof(Str));
    for (size_t i = 0; i < count; i++) {
        arguments[i] = str_from_cstr(argv[i + 2]);
    }
    Str output;
    Str problems;
    int exit_code = 2;
    Error error;
    if (toolchain_rc_wrap(&arena, arguments, count, &output, &problems, &exit_code, &error)) {
        fwrite(output.data, 1, output.length, stdout);
        fwrite(problems.data, 1, problems.length, stderr);
    } else {
        fprintf(stderr, "rcwrap: %s\n", error.message);
        exit_code = 2;
    }
    arena_free(&arena);
    return exit_code;
}

/* ------------------------------------------------------------------ timeflow */

typedef bool TfRule(Arena *arena, const Str *arguments, size_t argument_count, Str *output,
                    Str *problems, int *exit_code, TfxStats *stats, Error *error);

static int run_tf_rule(int argc, char **argv, TfRule *rule, const char *name) {
    Arena arena;
    arena_init(&arena, ARENA_BLOCK);
    size_t count = argc > 2 ? (size_t)(argc - 2) : 0;
    Str *arguments = arena_alloc(&arena, (count + 1) * sizeof(Str));
    for (size_t i = 0; i < count; i++) {
        arguments[i] = str_from_cstr(argv[i + 2]);
    }
    Str output;
    Str problems;
    int exit_code = 2;
    TfxStats stats;
    Error error;
    if (rule(&arena, arguments, count, &output, &problems, &exit_code, &stats, &error)) {
        fwrite(output.data, 1, output.length, stdout);
        fwrite(problems.data, 1, problems.length, stderr);
    } else {
        fprintf(stderr, "%s: %s\n", name, error.message);
        exit_code = 2;
    }
    arena_free(&arena);
    return exit_code;
}

int toolchain_cli_tf_nasm(int argc, char **argv) {
    return run_tf_rule(argc, argv, toolchain_tf_nasm, "tf-nasm");
}

int toolchain_cli_tf_gcc(int argc, char **argv) {
    return run_tf_rule(argc, argv, toolchain_tf_gcc, "tf-gcc");
}

int toolchain_cli_timeflow(int argc, char **argv, TimeflowUnitsFn *units) {
    if (argc < 3 || strcmp(argv[2], "build") != 0) {
        return -1;
    }
    Arena arena;
    arena_init(&arena, ARENA_BLOCK);
    TimeflowBuild build = { .root = STR_LIT("."), .output = print_line };
    bool has_root = false;
    int status = 0;
    for (int i = 3; i < argc && status == 0; i++) {
        if (strcmp(argv[i], "--frame") == 0 && i + 1 < argc) {
            Str value = str_from_cstr(argv[++i]);
            size_t colon = value.length;
            while (colon > 0 && value.data[colon - 1] != ':') {
                colon--;
            }
            build.frame_line = colon > 1 ? atoi(value.data + colon) : 0;
            build.frame_file = str_slice(value, 0, colon > 0 ? colon - 1 : 0);
            status = build.frame_line > 0 ? 0 : -1;
        } else if (argv[i][0] != '-' && !has_root) {
            build.root = str_from_cstr(argv[i]);
            has_root = true;
        } else {
            status = -1;
        }
    }
    if (status == 0) {
        Toolset toolset;
        toolset_resolve(&arena, &toolset);
        build.root = file_full_path(&arena, build.root);
        /* a relative marker is relative to the project (as the UI and the docs write it) */
        if (build.frame_file.length > 0 && !file_is_absolute(build.frame_file)) {
            build.frame_file = file_join(&arena, build.root, build.frame_file);
        }
        if (build.frame_file.length > 0) {
            build.frame_file = file_full_path(&arena, build.frame_file);
        }
        build.asmdbg = process_own_path(&arena);
        Vec c_units;
        if (units != nullptr && units(&arena, build.root, &c_units)) {
            build.c_units = &c_units;
        }
        Str program;
        Error error;
        if (toolchain_timeflow_build(&arena, &toolset, &build, &program, &error)) {
            printf("programa: %.*s\n", STR_PRINT(program));
        } else {
            status = fail(&error);
        }
    }
    arena_free(&arena);
    return status;
}

/* ------------------------------------------------------------------ new */

/* Reads the options of `new` into `options`; false on a wrong one. Of --com, --exe and
   --gui the first in that order wins, as in the Python version. */
static bool read_new_options(int argc, char **argv, NewProjectOptions *options) {
    bool has_name = false;
    bool is_com = false;
    bool is_exe = false;
    bool is_gui = false;
    *options = new_project_defaults((Str){ 0 }, STR_LIT("."));
    for (int i = 2; i < argc; i++) {
        const char *option = argv[i];
        bool has_value = i + 1 < argc;
        if (strcmp(option, "--dir") == 0 && has_value) {
            options->location = str_from_cstr(argv[++i]);
        } else if (strcmp(option, "--platform") == 0 && has_value) {
            Str platform = str_from_cstr(argv[++i]);
            bool is_both = str_equal(platform, STR_LIT("both"));
            options->has_windows = is_both || str_equal(platform, STR_LIT("windows"));
            options->has_linux = is_both || str_equal(platform, STR_LIT("linux"));
            if (!options->has_windows && !options->has_linux) {
                return false;
            }
        } else if (strcmp(option, "--main") == 0 && has_value) {
            options->language = new_project_main_from_text(str_from_cstr(argv[++i]));
            if (options->language == NEW_PROJECT_UNKNOWN_LANGUAGE) {
                return false;
            }
        } else if (strcmp(option, "--wrapper") == 0) {
            options->has_wrapper = true;
        } else if (strcmp(option, "--no-sample") == 0) {
            options->has_sample = false;
        } else if (strcmp(option, "--platform-inc") == 0) {
            options->has_platform_inc = true;
        } else if (strcmp(option, "--git") == 0) {
            options->has_git = true;
        } else if (strcmp(option, "--no-toml") == 0) {
            options->has_settings = false;
        } else if (strcmp(option, "--com") == 0) {
            is_com = true;
        } else if (strcmp(option, "--exe") == 0) {
            is_exe = true;
        } else if (strcmp(option, "--gui") == 0) {
            is_gui = true;
        } else if (option[0] != '-' && !has_name) {
            options->name = str_from_cstr(option);
            has_name = true;
        } else {
            return false;
        }
    }
    options->kind = is_com   ? NEW_PROJECT_DOS_COM
                    : is_exe ? NEW_PROJECT_DOS_EXE
                    : is_gui ? NEW_PROJECT_GUI
                             : NEW_PROJECT_CLI;
    return has_name;
}

int toolchain_cli_new(int argc, char **argv) {
    NewProjectOptions options;
    if (!read_new_options(argc, argv, &options)) {
        return -1;
    }
    Arena arena;
    arena_init(&arena, ARENA_BLOCK);
    options.location = file_full_path(&arena, options.location);
    NewProjectResult result;
    Error error;
    int status = 0;
    if (new_project_create(&arena, &options, &result, &error)) {
        printf("projeto criado em %.*s\n", STR_PRINT(result.root));
        for (size_t i = 0; i < result.files.count; i++) {
            printf("  %.*s\n", STR_PRINT(*(Str *)vec_at(&result.files, i)));
        }
        for (size_t i = 0; i < result.notes.count; i++) {
            printf("%.*s\n", STR_PRINT(*(Str *)vec_at(&result.notes, i)));
        }
    } else {
        status = fail(&error);
    }
    arena_free(&arena);
    return status;
}
