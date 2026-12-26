/*
 * tests/license_tool.c — runs one license operation with the server, key, folder, version and
 * date given, for tests/test_core_license.py.
 *
 *     license_tool SERVER PUBLIC_KEY_HEX FOLDER MAJOR NOW COMMAND [ARGUMENT]
 *
 * COMMAND: status, machine, tick (what the server's thread does), refresh, activate KEY,
 * deactivate, import FILE. Prints {"ok", "error", "status"}; `machine` prints the identifier.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/json.h"
#include "base/machine.h"
#include "license/license.h"

static Str bytes_of(Arena *arena, const char *hex) {
    size_t length = strlen(hex) / 2;
    char *bytes = arena_alloc(arena, length + 1);
    for (size_t i = 0; i < length; i++) {
        char pair[3] = { hex[2 * i], hex[2 * i + 1], '\0' };
        bytes[i] = (char)strtoul(pair, nullptr, 16);
    }
    return (Str){ bytes, length };
}

int main(int argc, char **argv) {
    if (argc < 7) {
        return 2;
    }
    Arena arena;
    arena_init(&arena, 64 * 1024);
    LicenseContext context = {
        .server = str_from_cstr(argv[1]),
        .public_key = bytes_of(&arena, argv[2]),
        .folder = str_from_cstr(argv[3]),
        .major = atoi(argv[4]),
        .now = strtoll(argv[5], nullptr, 10),
    };
    const char *command = argv[6];
    Str argument = argc > 7 ? str_from_cstr(argv[7]) : (Str){ 0 };
    Error error = { 0 };
    bool is_ok = true;
    if (strcmp(command, "machine") == 0) {
        Str machine;
        is_ok = machine_identifier(&arena, &machine, &error);
        printf("%.*s\n", STR_PRINT(machine));
        return is_ok ? 0 : 1;
    }
    if (strcmp(command, "tick") == 0 || strcmp(command, "refresh") == 0) {
        is_ok = license_refresh(&arena, &context, strcmp(command, "refresh") == 0, &error);
    } else if (strcmp(command, "activate") == 0) {
        is_ok = license_activate(&arena, &context, argument, &error);
    } else if (strcmp(command, "deactivate") == 0) {
        is_ok = license_deactivate(&arena, &context, &error);
    } else if (strcmp(command, "import") == 0) {
        is_ok = license_import(&arena, &context, argument, &error);
    }
    LicenseStatus status = license_status(&arena, &context);
    Value *answer = value_new_object(&arena);
    value_object_set(answer, STR_LIT("ok"), value_new_bool(&arena, is_ok));
    value_object_set(answer, STR_LIT("error"),
                     value_new_string(&arena, str_from_cstr(error.message)));
    value_object_set(answer, STR_LIT("status"), license_status_value(&arena, &context, &status));
    StrBuilder text;
    str_builder_init(&text, &arena);
    json_write(&text, answer, 0);
    printf("%.*s\n", STR_PRINT(str_builder_result(&text)));
    arena_free(&arena);
    return 0;
}
