/*
 * license/cli.c — see cli.h.
 */
#include "license/cli.h"

#include <stdio.h>
#include <string.h>

#include "base/json.h"
#include "license/license.h"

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

/* A build of the source: no license to speak of. */
static int answer_unlicensed(Arena *arena, bool is_json) {
    if (is_json) {
        Value *status = value_new_object(arena);
        value_object_set(status, STR_LIT("required"), value_new_bool(arena, false));
        value_object_set(status, STR_LIT("allowed"), value_new_bool(arena, true));
        print_answer(arena, true, &(Error){ 0 }, status);
    } else {
        printf("Esta cópia foi compilada do código-fonte e não usa licença.\n");
    }
    return 0;
}

static int run(Arena *arena, const char *command, const char *argument, bool is_json) {
    LicenseContext context;
    if (!license_context(arena, &context)) {
        return answer_unlicensed(arena, is_json);
    }
    bool is_ok = true;
    Error error = { 0 };
    if (strcmp(command, "activate") == 0) {
        is_ok = license_activate(arena, &context, str_from_cstr(argument), &error);
    } else if (strcmp(command, "import") == 0) {
        is_ok = license_import(arena, &context, str_from_cstr(argument), &error);
    } else if (strcmp(command, "refresh") == 0) {
        is_ok = license_refresh(arena, &context, true, &error);
    } else if (strcmp(command, "deactivate") == 0) {
        is_ok = license_deactivate(arena, &context, &error);
    }
    LicenseStatus status = license_status(arena, &context);
    if (is_json) {
        print_answer(arena, is_ok, &error, license_status_value(arena, &context, &status));
    } else {
        if (!is_ok) {
            fprintf(stderr, "%s\n", error.message);
        }
        printf("%.*s\n", STR_PRINT(status.message));
    }
    bool is_status = strcmp(command, "status") == 0;
    return (is_status ? status.is_allowed : is_ok) ? 0 : 1;
}

int license_cli(int argc, char **argv) {
    bool is_json = argc > 3 && strcmp(argv[argc - 1], "--json") == 0;
    int count = argc - (is_json ? 1 : 0);
    if (count < 3) {
        return -1;
    }
    const char *command = argv[2];
    bool takes_argument = strcmp(command, "activate") == 0 || strcmp(command, "import") == 0;
    bool is_known = takes_argument || strcmp(command, "status") == 0
                    || strcmp(command, "refresh") == 0 || strcmp(command, "deactivate") == 0;
    if (!is_known || count != (takes_argument ? 4 : 3)) {
        return -1;
    }
    Arena arena;
    arena_init(&arena, 64 * 1024);
    int status = run(&arena, command, takes_argument ? argv[3] : nullptr, is_json);
    arena_free(&arena);
    return status;
}
