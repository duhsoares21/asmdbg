/*
 * tests/value_tool.c — command-line access to the JSON and TOML code, for the differential
 * tests in tests/test_core_base.py.
 *
 *     value_tool json INDENT FILE    parses a JSON file and writes it back with json_write
 *     value_tool toml FILE           parses a TOML file and writes the tree as JSON
 *
 * The pytest side runs the same files through Python's json and tomllib and requires the
 * exact same bytes. On a parse error the message goes to stderr and the exit code is 1.
 */
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/json.h"
#include "base/toml.h"

int main(int argc, char **argv) {
    bool is_json = argc == 4 && strcmp(argv[1], "json") == 0;
    bool is_toml = argc == 3 && strcmp(argv[1], "toml") == 0;
    if (!is_json && !is_toml) {
        fprintf(stderr, "usage: value_tool json INDENT FILE | value_tool toml FILE\n");
        return 2;
    }

    Arena arena;
    arena_init(&arena, 64 * 1024);
    Error error;
    Str text;
    Value *value;
    Str path = str_from_cstr(argv[argc - 1]);
    bool ok = file_read_all(&arena, path, &text, &error) &&
              (is_json ? json_parse(&arena, text, &value, &error)
                       : toml_parse(&arena, text, &value, &error));
    if (!ok) {
        fprintf(stderr, "%s\n", error.message);
        return 1;
    }

    StrBuilder builder;
    str_builder_init(&builder, &arena);
    json_write(&builder, value, is_json ? atoi(argv[2]) : 0);
    Str result = str_builder_result(&builder);
    _setmode(_fileno(stdout), _O_BINARY);
    fwrite(result.data, 1, result.length, stdout);
    arena_free(&arena);
    return 0;
}
