/*
 * update/cli.c — see cli.h.
 */
#include "update/cli.h"

#include <stdio.h>
#include <string.h>

#include "base/clock.h"
#include "base/json.h"
#include "update/update.h"

constexpr double PROGRESS_INTERVAL = 0.3;
constexpr double MEGABYTE = 1024.0 * 1024.0;

typedef struct {
    const char *command;
    bool is_daily;
    bool is_json;
} Options;

static bool read_options(int argc, char **argv, Options *options) {
    static const char *const COMMANDS[] = { "status", "check", "download", "install" };
    if (argc < 3) {
        return false;
    }
    *options = (Options){ .command = argv[2] };
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            options->is_json = true;
        } else if (strcmp(argv[i], "--daily") == 0 && strcmp(options->command, "check") == 0) {
            options->is_daily = true;
        } else {
            return false;
        }
    }
    for (size_t i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; i++) {
        if (strcmp(options->command, COMMANDS[i]) == 0) {
            return true;
        }
    }
    return false;
}

static void print_progress(void *context, uint64_t done, uint64_t total) {
    double *last = context;
    double now = clock_seconds();
    if (total == 0 || (now - *last < PROGRESS_INTERVAL && done < total)) {
        return;
    }
    *last = now;
    printf("baixando: %d%% (%.0f de %.0f MB)\n", (int)(done * 100 / total), (double)done / MEGABYTE,
           (double)total / MEGABYTE);
    fflush(stdout);
}

static void print_answer(Arena *arena, bool is_ok, const Error *error, Value *status) {
    Value *answer = value_new_object(arena);
    value_object_set(answer, STR_LIT("ok"), value_new_bool(arena, is_ok));
    value_object_set(answer, STR_LIT("error"),
                     value_new_string(arena, str_from_cstr(error->message)));
    value_object_set(answer, STR_LIT("status"), status);
    StrBuilder text;
    str_builder_init(&text, arena);
    json_write(&text, answer, 0);
    printf("%.*s\n", STR_PRINT(str_builder_result(&text)));
}

/* A build of the source, or the copy of the Microsoft Store. */
static int answer_without_channel(Arena *arena, bool is_json) {
    if (is_json) {
        Value *status = value_new_object(arena);
        value_object_set(status, STR_LIT("channel"), value_new_bool(arena, false));
        print_answer(arena, true, &(Error){ 0 }, status);
    } else {
        printf("Esta cópia não se atualiza sozinha: a da Microsoft Store é atualizada pela Store, e a "
               "compilada do código-fonte, por quem a compila.\n");
    }
    return 0;
}

static void print_status(const UpdateContext *context, const UpdateStatus *status) {
    if (!status->is_available) {
        printf("asmdbg %.*s%s\n", STR_PRINT(context->version),
               status->checked == 0 ? ". Ainda não procurei atualização." : ": é a versão mais nova.");
        return;
    }
    printf("asmdbg %.*s. Há uma versão nova: %.*s (%.0f MB%s).\n", STR_PRINT(context->version),
           STR_PRINT(status->version), (double)status->size / MEGABYTE,
           status->is_downloaded ? ", já baixada" : "");
    if (status->notes.length > 0) {
        printf("%.*s\n", STR_PRINT(status->notes));
    }
}

static int run(Arena *arena, const Options *options) {
    UpdateContext context;
    if (!update_context(arena, &context)) {
        return answer_without_channel(arena, options->is_json);
    }
    bool is_ok = true;
    Error error = { 0 };
    if (strcmp(options->command, "check") == 0) {
        is_ok = update_check(arena, &context, !options->is_daily, &error);
    } else if (strcmp(options->command, "download") == 0) {
        double last = 0.0;
        is_ok = update_download(arena, &context, print_progress, &last, &error);
    } else if (strcmp(options->command, "install") == 0) {
        is_ok = update_install(arena, &context, &error);
    }
    UpdateStatus status = update_status(arena, &context);
    if (options->is_json) {
        print_answer(arena, is_ok, &error, update_status_value(arena, &context, &status));
    } else if (!is_ok) {
        fprintf(stderr, "%s\n", error.message);
    } else {
        print_status(&context, &status);
    }
    return is_ok ? 0 : 1;
}

int update_cli(int argc, char **argv) {
    Options options;
    if (!read_options(argc, argv, &options)) {
        return -1;
    }
    Arena arena;
    arena_init(&arena, 64 * 1024);
    int status = run(&arena, &options);
    arena_free(&arena);
    return status;
}
