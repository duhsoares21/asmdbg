/*
 * main.c — entry point of asmdbg.
 *
 *     asmdbg --version
 *     asmdbg check [--config FILE] [--root DIR] [--format text|json|sarif] [-o FILE]
 *     asmdbg run [--config FILE] [--root DIR] [--gdb PATH] [--check-alignment] PROGRAM
 *                     [ARGS...]
 *     asmdbg serve
 *     asmdbg link [-o OUT] [--map FILE] [--no-map] [--info] OBJECTS...
 *     asmdbg docs fetch [--offline] [--folder DIR] [SOURCES...]
 *     asmdbg docs build [--offline] [--dir DIR] [SOURCES...]
 *     asmdbg tools status|install|configure|build ...
 *     asmdbg servers list|install ...
 *     asmdbg rcwrap WINDRES [OPTIONS] SOURCE.rc OUTPUT
 *     asmdbg new NAME [OPTIONS]
 *     asmdbg license status|activate|refresh|deactivate|import ...
 *     asmdbg update status|check|download|install ...
 *
 * `check` runs the static analysis, like `asmdbg check`: the report goes to standard output,
 * or to FILE with -o (then only the summary line is printed). The exit code is 0 with no
 * findings, 1 with findings and 2 when the analysis could not run.
 *
 * `run` runs PROGRAM under gdb, like `asmdbg run`: its output, then the crash explanation or
 * how it ended. The exit code is 0, 3 when the program crashed, and 2 when it could not run.
 *
 * `serve` speaks the UI's JSON protocol on standard input and output (server/serve).
 *
 * `link` is asmdbg's OMF linker, the one the build of a DOS .EXE project uses: objects of
 * `nasm -f obj` become an MZ program (and a .map), like `asmdbg link`. With --info it only
 * describes the objects and programs given. The exit code is 1 when linking fails.
 *
 * `docs fetch` downloads the pinned documentation sources (all, or the keys given) into the
 * documentation folder's downloads/, or into DIR, skipping files already there with the
 * pinned SHA-256; it prints where each source is. The exit code is 1 when a source fails.
 *
 * `docs build` builds the offline documentation (all sources, or the keys given) into the
 * documentation folder, or DIR: fetches what is missing into downloads/, converts each source
 * and writes docs.index, printing the progress (docs/build). The exit code is 1 when it fails.
 *
 * `tools`, `servers`, `rcwrap` and `new` are the toolchain's commands: see toolchain/cli.h.
 *
 * `license` shows and changes the license (license/cli). In the program sold on the site,
 * `check`, `run`, `link`, `new`, `tools configure|build` and `timeflow` need one, and exit with
 * 2 without it. The rules CMake runs during a build (`rcwrap`, `tf-nasm`, `tf-gcc`) do not ask:
 * the build that calls them already did.
 *
 * `update` finds, downloads and installs a new version of the program sold on the site
 * (update/cli); it needs no license.
 *
 * This file stays a thin dispatcher: each command hands the work to its module. It is the
 * only place allowed to call exit() or print usage.
 */
#include <stdio.h>
#include <string.h>

#include "analysis/check.h"
#include "analysis/report.h"
#include "base/arena.h"
#include "base/file.h"
#include "docs/build.h"
#include "docs/fetch.h"
#include "docs/sources.h"
#include "dos/mz.h"
#include "dos/omf.h"
#include "gdb/runner.h"
#include "license/cli.h"
#include "license/license.h"
#include "server/serve.h"
#include "server/timeflow.h"
#include "toolchain/cli.h"
#include "toolchain/toolset.h"
#include "update/cli.h"

constexpr size_t ARENA_BLOCK = 4 * 1024 * 1024;

static void print_usage(void) {
    fprintf(stderr, "usage: asmdbg --version\n"
                    "       asmdbg check [--config FILE] [--root DIR]"
                    " [--format text|json|sarif] [-o FILE]\n"
                    "       asmdbg run [--config FILE] [--root DIR] [--gdb PATH]"
                    " [--check-alignment] PROGRAM [ARGS...]\n"
                    "       asmdbg serve\n"
                    "       asmdbg link [-o OUT] [--map FILE] [--no-map] [--info]"
                    " OBJECTS...\n"
                    "       asmdbg docs fetch [--offline] [--folder DIR] [SOURCES...]\n"
                    "       asmdbg docs build [--offline] [--dir DIR] [SOURCES...]\n"
                    "       asmdbg tools status [--json]\n"
                    "       asmdbg tools install [--only mingw|cmake|ninja|nasm]...\n"
                    "       asmdbg tools configure [ROOT] [--release]\n"
                    "       asmdbg tools build [ROOT] [--clean] [--release]\n"
                    "       asmdbg servers list [--json]\n"
                    "       asmdbg servers install KEY...\n"
                    "       asmdbg rcwrap WINDRES [OPTIONS] SOURCE.rc OUTPUT\n"
                    "       asmdbg new NAME [--dir DIR] [--platform windows|linux|both]"
                    " [--main asm|c|only-c] [--wrapper] [--gui|--com|--exe] [--no-sample]"
                    " [--platform-inc] [--git] [--no-toml]\n"
                    "       asmdbg license status|refresh|deactivate [--json]\n"
                    "       asmdbg license activate KEY [--json]\n"
                    "       asmdbg license import FILE [--json]\n"
                    "       asmdbg update status|check|download|install [--json]\n");
}

/* Whether the command does the work a license is for. */
static bool needs_license(int argc, char **argv) {
    static const char *const COMMANDS[] = { "check", "run", "link", "new", "timeflow" };
    for (size_t i = 0; argc >= 2 && i < sizeof COMMANDS / sizeof COMMANDS[0]; i++) {
        if (strcmp(argv[1], COMMANDS[i]) == 0) {
            return true;
        }
    }
    return argc >= 3 && strcmp(argv[1], "tools") == 0
           && (strcmp(argv[2], "build") == 0 || strcmp(argv[2], "configure") == 0);
}

/* Asks for the license; without it, says why on standard error. */
static bool has_license(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    Error error;
    bool is_allowed = license_require(&arena, &error);
    if (!is_allowed) {
        fprintf(stderr, "%s\n", error.message);
    }
    arena_free(&arena);
    return is_allowed;
}

typedef struct {
    Str config;
    Str root;
    Str format;
    Str output;
} CheckOptions;

/* Reads the options of `check`; false on an unknown option or a missing value. */
static bool read_check_options(int argc, char **argv, CheckOptions *options) {
    *options = (CheckOptions){ .config = STR_LIT("asmdbg.toml"), .format = STR_LIT("text") };
    for (int i = 2; i < argc; i++) {
        const char *option = argv[i];
        if (i + 1 == argc) {
            return false;
        }
        Str value = str_from_cstr(argv[++i]);
        if (strcmp(option, "--config") == 0) {
            options->config = value;
        } else if (strcmp(option, "--root") == 0) {
            options->root = value;
        } else if (strcmp(option, "--format") == 0) {
            options->format = value;
        } else if (strcmp(option, "--output") == 0 || strcmp(option, "-o") == 0) {
            options->output = value;
        } else {
            return false;
        }
    }
    return str_equal(options->format, STR_LIT("text"))
           || str_equal(options->format, STR_LIT("json"))
           || str_equal(options->format, STR_LIT("sarif"));
}

/* The last line of a report: its summary. */
static Str last_line(Str text) {
    while (text.length > 0 && text.data[text.length - 1] == '\n') {
        text.length -= 1;
    }
    size_t start = text.length;
    while (start > 0 && text.data[start - 1] != '\n') {
        start -= 1;
    }
    return str_slice(text, start, text.length);
}

static int run_check(Arena *arena, const CheckOptions *options) {
    Project project;
    Vec findings;
    Error error;
    /* A nasm the project names comes first, then asmdbg's own, then one on PATH. */
    Toolset toolset;
    toolset_resolve(arena, &toolset);
    toolset_put_on_path(arena, &toolset);
    CCompiler c_compiler = { toolset.paths[TOOL_GCC], nullptr };
    bool is_done = project_load(arena, options->config, options->root, &project, &error)
                   && check_project(arena, &project, toolset.paths[TOOL_NASM], &c_compiler, false,
                                    &findings, &error);
    if (!is_done) {
        fprintf(stderr, "asmdbg: %s\n", error.message);
        return 2;
    }
    Str version = STR_LIT(ASMDBG_VERSION);
    Str report = str_equal(options->format, STR_LIT("json"))
                     ? report_json(arena, &findings, version)
                 : str_equal(options->format, STR_LIT("sarif"))
                     ? report_sarif(arena, &findings, version)
                     : report_text(arena, &findings);
    if (options->output.length > 0) {
        if (!file_write_all(options->output, report, &error)) {
            fprintf(stderr, "asmdbg: %s\n", error.message);
            return 2;
        }
        Str summary = last_line(report_text(arena, &findings));
        printf("%.*s\n", STR_PRINT(summary));
    } else {
        fwrite(report.data, 1, report.length, stdout);
    }
    return findings.count > 0 ? 1 : 0;
}

/* Reads the options of `run`: options until the program, then its arguments as they are. */
static bool read_run_options(Arena *arena, int argc, char **argv, GdbRunOptions *options) {
    *options = (GdbRunOptions){ 0 };
    vec_init(&options->arguments, arena, sizeof(Str));
    int i = 2;
    for (; i < argc && argv[i][0] == '-'; i++) {
        const char *option = argv[i];
        if (strcmp(option, "--check-alignment") == 0) {
            options->check_alignment = true;
            continue;
        }
        if (i + 1 == argc) {
            return false;
        }
        Str value = str_from_cstr(argv[++i]);
        if (strcmp(option, "--config") == 0) {
            options->config = value;
        } else if (strcmp(option, "--root") == 0) {
            options->root = value;
        } else if (strcmp(option, "--gdb") == 0) {
            options->gdb = value;
        } else {
            return false;
        }
    }
    if (i == argc) {
        return false;
    }
    options->program = str_from_cstr(argv[i]);
    for (i += 1; i < argc; i++) {
        *(Str *)vec_push(&options->arguments) = str_from_cstr(argv[i]);
    }
    return true;
}

static int run_program(Arena *arena, const GdbRunOptions *options) {
    Str output;
    Str problem;
    int status = gdb_run(arena, options, &output, &problem);
    fwrite(output.data, 1, output.length, stdout);
    fwrite(problem.data, 1, problem.length, stderr);
    return status;
}

typedef struct {
    Vec objects;                /* Str */
    Str output;
    Str map;
    bool has_no_map;
    bool is_info;
} LinkOptions;

static bool read_link_options(Arena *arena, int argc, char **argv, LinkOptions *options) {
    *options = (LinkOptions){ 0 };
    vec_init(&options->objects, arena, sizeof(Str));
    for (int i = 2; i < argc; i++) {
        const char *option = argv[i];
        if (strcmp(option, "--no-map") == 0) {
            options->has_no_map = true;
        } else if (strcmp(option, "--info") == 0) {
            options->is_info = true;
        } else if (strcmp(option, "-o") == 0 || strcmp(option, "--output") == 0
                   || strcmp(option, "--map") == 0) {
            if (i + 1 == argc) {
                return false;
            }
            Str value = str_from_cstr(argv[++i]);
            *(strcmp(option, "--map") == 0 ? &options->map : &options->output) = value;
        } else if (option[0] == '-' && option[1] != '\0') {
            return false;
        } else {
            *(Str *)vec_push(&options->objects) = str_from_cstr(option);
        }
    }
    return options->objects.count > 0;
}

/* `path` with its extension replaced (Python's Path.with_suffix), slashes made backslashes
   as Python prints a Windows path. */
static Str with_suffix(Arena *arena, Str path, const char *suffix) {
    size_t end = path.length;
    size_t name = path.length;
    while (name > 0 && path.data[name - 1] != '\\' && path.data[name - 1] != '/') {
        name -= 1;
    }
    for (size_t dot = path.length; dot > name + 1; dot--) {
        if (path.data[dot - 1] == '.') {
            end = dot - 1;
            break;
        }
    }
    return str_format(arena, "%.*s%s", (int)end, path.data, suffix);
}

static Str windows_path(Arena *arena, Str path) {
    char *copy = arena_alloc(arena, path.length + 1);
    for (size_t i = 0; i < path.length; i++) {
        copy[i] = path.data[i] == '/' ? '\\' : path.data[i];
    }
    return (Str){ copy, path.length };
}

static int describe_objects(Arena *arena, const LinkOptions *options) {
    for (size_t i = 0; i < options->objects.count; i++) {
        Str path = *(Str *)vec_at(&options->objects, i);
        Str data;
        Str text;
        Error error;
        DosOmfModule module;
        const uint8_t *bytes = nullptr;
        bool is_read = file_read_all(arena, path, &data, &error);
        if (is_read) {
            bytes = (const uint8_t *)data.data;
            bool is_mz = data.length >= 2 && ((bytes[0] == 'M' && bytes[1] == 'Z')
                                              || (bytes[0] == 'Z' && bytes[1] == 'M'));
            is_read = is_mz ? dos_mz_describe(arena, bytes, data.length, &text, &error)
                            : dos_omf_read(arena, bytes, data.length, path, &module, &error);
            if (is_read && !is_mz) {
                text = dos_omf_describe(arena, &module);
            }
        }
        if (!is_read) {
            fprintf(stderr, "erro de link: %s\n", error.message);
            return 1;
        }
        printf("%s== %.*s\n%.*s\n", i > 0 ? "\n" : "", STR_PRINT(windows_path(arena, path)),
               STR_PRINT(text));
    }
    return 0;
}

static int link_objects(Arena *arena, const LinkOptions *options) {
    if (options->is_info) {
        return describe_objects(arena, options);
    }
    Str first = *(Str *)vec_at(&options->objects, 0);
    Str output = windows_path(arena, options->output.length > 0 ? options->output
                                                                : with_suffix(arena, first, ".exe"));
    Str map = options->has_no_map           ? (Str){ 0 }
              : options->map.length > 0     ? windows_path(arena, options->map)
                                            : with_suffix(arena, output, ".map");
    DosOmfLink link;
    Error error;
    if (!dos_omf_link_files(arena, options->objects.items, (int)options->objects.count, output, map,
                            &link, &error)) {
        fprintf(stderr, "erro de link: %s\n", error.message);
        return 1;
    }
    for (size_t i = 0; i < link.warnings.count; i++) {
        fprintf(stderr, "aviso: %.*s\n", STR_PRINT(*(Str *)vec_at(&link.warnings, i)));
    }
    printf("%.*s (%zu bytes; entrada %04llX:%04llX, pilha %04llX:%04llX, %zu relocacoes)",
           STR_PRINT(output), link.exe.length, (unsigned long long)link.entry_cs,
           (unsigned long long)link.entry_ip, (unsigned long long)link.stack_ss,
           (unsigned long long)link.stack_sp, link.relocations.count);
    if (map.length > 0) {
        printf("; mapa em %.*s", STR_PRINT(map));
    }
    printf("\n");
    return 0;
}

typedef struct {
    Vec sources;                /* const DocsSource * */
    Str folder;                 /* fetch: the downloads; build: the documentation; empty: default */
    bool is_offline;
} FetchOptions;

/* The options of `docs fetch` and `docs build`: the folder option is --folder for the first,
   --dir for the second. */
static bool read_fetch_options(Arena *arena, int argc, char **argv, const char *folder_option,
                               FetchOptions *options) {
    *options = (FetchOptions){ 0 };
    vec_init(&options->sources, arena, sizeof(const DocsSource *));
    for (int i = 3; i < argc; i++) {
        const char *option = argv[i];
        if (strcmp(option, "--offline") == 0) {
            options->is_offline = true;
        } else if (strcmp(option, folder_option) == 0) {
            if (i + 1 == argc) {
                return false;
            }
            options->folder = str_from_cstr(argv[++i]);
        } else if (option[0] == '-') {
            return false;
        } else {
            const DocsSource *source = docs_source_find(str_from_cstr(option));
            if (source == nullptr) {
                fprintf(stderr, "fonte desconhecida: %s\n", option);
                return false;
            }
            *(const DocsSource **)vec_push(&options->sources) = source;
        }
    }
    if (options->sources.count == 0) {
        for (size_t i = 0; i < DOCS_SOURCE_COUNT; i++) {
            *(const DocsSource **)vec_push(&options->sources) = &DOCS_SOURCES[i];
        }
    }
    return true;
}

static void print_progress([[maybe_unused]] void *context, Str message) {
    printf("%.*s\n", STR_PRINT(message));
    fflush(stdout);
}

static int fetch_docs(Arena *arena, const FetchOptions *options) {
    Str folder = options->folder.length > 0
                 ? options->folder
                 : file_join(arena, docs_fetch_folder(arena), STR_LIT("downloads"));
    for (size_t i = 0; i < options->sources.count; i++) {
        const DocsSource *source = *(const DocsSource **)vec_at(&options->sources, i);
        Str path;
        Error error;
        if (!docs_fetch(arena, source, folder, options->is_offline, print_progress, nullptr, &path,
                        &error)) {
            fprintf(stderr, "%s\n", error.message);
            return 1;
        }
        printf("%s: %.*s\n", source->key, STR_PRINT(path));
    }
    return 0;
}

static int build_docs(Arena *arena, const FetchOptions *options) {
    Str folder = options->folder.length > 0 ? options->folder : docs_fetch_folder(arena);
    Str index_path;
    size_t page_count;
    Error error;
    if (!docs_build(arena, folder, &options->sources, options->is_offline, print_progress,
                    nullptr, &index_path, &page_count, &error)) {
        fprintf(stderr, "%s\n", error.message);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("asmdbg %s\n", ASMDBG_VERSION);
        return 0;
    }
    if (needs_license(argc, argv) && !has_license()) {
        return 2;
    }
    if (argc >= 2 && strcmp(argv[1], "license") == 0) {
        int status = license_cli(argc, argv);
        if (status >= 0) {
            return status;
        }
    }
    if (argc >= 2 && strcmp(argv[1], "update") == 0) {
        int status = update_cli(argc, argv);
        if (status >= 0) {
            return status;
        }
    }
    if (argc >= 2 && strcmp(argv[1], "check") == 0) {
        CheckOptions options;
        if (!read_check_options(argc, argv, &options)) {
            print_usage();
            return 2;
        }
        Arena arena;
        arena_init(&arena, ARENA_BLOCK);
        int status = run_check(&arena, &options);
        arena_free(&arena);
        return status;
    }
    if (argc >= 2 && strcmp(argv[1], "run") == 0) {
        Arena arena;
        arena_init(&arena, ARENA_BLOCK);
        GdbRunOptions options;
        int status = 2;
        if (read_run_options(&arena, argc, argv, &options)) {
            status = run_program(&arena, &options);
        } else {
            print_usage();
        }
        arena_free(&arena);
        return status;
    }
    if (argc == 2 && strcmp(argv[1], "serve") == 0) {
        return serve_run();
    }
    if (argc >= 2 && strcmp(argv[1], "link") == 0) {
        Arena arena;
        arena_init(&arena, ARENA_BLOCK);
        LinkOptions options;
        int status = 2;
        if (read_link_options(&arena, argc, argv, &options)) {
            status = link_objects(&arena, &options);
        } else {
            print_usage();
        }
        arena_free(&arena);
        return status;
    }
    bool is_fetch = argc >= 3 && strcmp(argv[1], "docs") == 0 && strcmp(argv[2], "fetch") == 0;
    bool is_build = argc >= 3 && strcmp(argv[1], "docs") == 0 && strcmp(argv[2], "build") == 0;
    if (is_fetch || is_build) {
        Arena arena;
        arena_init(&arena, ARENA_BLOCK);
        FetchOptions options;
        int status = 2;
        if (read_fetch_options(&arena, argc, argv, is_fetch ? "--folder" : "--dir", &options)) {
            status = is_fetch ? fetch_docs(&arena, &options) : build_docs(&arena, &options);
        } else {
            print_usage();
        }
        arena_free(&arena);
        return status;
    }
    if (argc >= 2 && strcmp(argv[1], "tools") == 0) {
        int status = toolchain_cli_tools(argc, argv);
        if (status >= 0) {
            return status;
        }
    }
    if (argc >= 2 && strcmp(argv[1], "servers") == 0) {
        int status = toolchain_cli_servers(argc, argv);
        if (status >= 0) {
            return status;
        }
    }
    if (argc >= 2 && strcmp(argv[1], "rcwrap") == 0) {
        return toolchain_cli_rc_wrap(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "tf-nasm") == 0) {
        return toolchain_cli_tf_nasm(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "tf-gcc") == 0) {
        return toolchain_cli_tf_gcc(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "timeflow") == 0) {
        int status = toolchain_cli_timeflow(argc, argv, timeflow_project_c_units);
        if (status >= 0) {
            return status;
        }
    }
    if (argc >= 2 && strcmp(argv[1], "new") == 0) {
        int status = toolchain_cli_new(argc, argv);
        if (status >= 0) {
            return status;
        }
    }

    print_usage();
    return 2;
}
