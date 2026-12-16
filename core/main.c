/*
 * main.c — entry point of asmdbg-core.
 *
 *     asmdbg-core --version
 *     asmdbg-core check [--config FILE] [--root DIR] [--format text|json|sarif] [-o FILE]
 *     asmdbg-core run [--config FILE] [--root DIR] [--gdb PATH] [--check-alignment] PROGRAM
 *                     [ARGS...]
 *
 * `check` runs the static analysis, like `asmdbg check`: the report goes to standard output,
 * or to FILE with -o (then only the summary line is printed). The exit code is 0 with no
 * findings, 1 with findings and 2 when the analysis could not run.
 *
 * `run` runs PROGRAM under gdb, like `asmdbg run`: its output, then the crash explanation or
 * how it ended. The exit code is 0, 3 when the program crashed, and 2 when it could not run.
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
#include "gdb/runner.h"

constexpr size_t ARENA_BLOCK = 4 * 1024 * 1024;

static void print_usage(void) {
    fprintf(stderr, "usage: asmdbg-core --version\n"
                    "       asmdbg-core check [--config FILE] [--root DIR]"
                    " [--format text|json|sarif] [-o FILE]\n"
                    "       asmdbg-core run [--config FILE] [--root DIR] [--gdb PATH]"
                    " [--check-alignment] PROGRAM [ARGS...]\n");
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
    /* TODO(C8): asmdbg's own nasm comes from the toolchain module; until then the project's
       nasm or the one on PATH is used. */
    bool is_done = project_load(arena, options->config, options->root, &project, &error)
                   && check_project(arena, &project, (Str){ 0 }, false, &findings, &error);
    if (!is_done) {
        fprintf(stderr, "asmdbg: %s\n", error.message);
        return 2;
    }
    Str version = STR_LIT(ASMDBG_CORE_VERSION);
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

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("asmdbg-core %s\n", ASMDBG_CORE_VERSION);
        return 0;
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

    print_usage();
    return 2;
}
