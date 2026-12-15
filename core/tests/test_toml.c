/*
 * tests/test_toml.c — TOML constructs used by asmdbg's files, and the errors.
 *
 * Results are checked through their JSON form, which is short to write and shows the whole
 * tree at once. tests/test_core_base.py also compares every .toml file in the repository
 * with Python's tomllib.
 */
#include "base/json.h"
#include "base/toml.h"
#include "tests/check.h"

static Arena arena;

static Str toml_as_json(Str text) {
    Value *value;
    Error error;
    if (!toml_parse(&arena, text, &value, &error)) {
        return str_format(&arena, "error: %s", error.message);
    }
    StrBuilder builder;
    str_builder_init(&builder, &arena);
    json_write(&builder, value, 0);
    return str_builder_result(&builder);
}

static void test_keys_values_and_comments(void) {
    CHECK_STR(toml_as_json(STR_LIT(
                  "# comment\n"
                  "sources = [\"src/*.asm\"]   # trailing comment\n"
                  "count = 1_000\n"
                  "hex = 0xFF\n"
                  "ratio = 2.5\n"
                  "enabled = true\n"
                  "\"src/a.asm:main\" = 'STK004'\n"
                  "dotted.key = -3\n")),
              STR_LIT("{\"sources\": [\"src/*.asm\"], \"count\": 1000, \"hex\": 255, "
                      "\"ratio\": 2.5, \"enabled\": true, \"src/a.asm:main\": \"STK004\", "
                      "\"dotted\": {\"key\": -3}}"));
}

static void test_tables_and_arrays_of_tables(void) {
    CHECK_STR(toml_as_json(STR_LIT(
                  "[project]\n"
                  "entry_points = [\"Tile\"]\n"
                  "[project.suppress]\n"
                  "\"a:b\" = \"X\"\n"
                  "[[abi_rule]]\n"
                  "match = \"main\"\n"
                  "[[abi_rule]]\n"
                  "match = \"*_sysv\"\n"
                  "[[variants.bad.detail]]\n"
                  "line = 3\n")),
              STR_LIT("{\"project\": {\"entry_points\": [\"Tile\"], \"suppress\": {\"a:b\": \"X\"}}, "
                      "\"abi_rule\": [{\"match\": \"main\"}, {\"match\": \"*_sysv\"}], "
                      "\"variants\": {\"bad\": {\"detail\": [{\"line\": 3}]}}}"));
}

static void test_multi_line_values(void) {
    CHECK_STR(toml_as_json(STR_LIT(
                  "notes = \"\"\"\nfirst\nsecond \\\n    joined\"\"\"\n"
                  "raw = '''C:\\path\\''''\n"
                  "list = [\n  1, # one\n  2,\n]\n"
                  "inline = { a = 1, b.c = \"x\" }\n")),
              STR_LIT("{\"notes\": \"first\\nsecond joined\", \"raw\": \"C:\\\\path\\\\'\", "
                      "\"list\": [1, 2], \"inline\": {\"a\": 1, \"b\": {\"c\": \"x\"}}}"));
}

static void test_windows_line_endings(void) {
    CHECK_STR(toml_as_json(STR_LIT("a = \"\"\"x\r\ny\"\"\"\r\n[t]\r\nb = 1\r\n")),
              STR_LIT("{\"a\": \"x\\ny\", \"t\": {\"b\": 1}}"));
}

static void test_escapes(void) {
    CHECK_STR(toml_as_json(STR_LIT("s = \"tab\\t\\u00e9\\U0001F600\\\"\"\n")),
              STR_LIT("{\"s\": \"tab\\t\xC3\xA9\xF0\x9F\x98\x80\\\"\"}"));
}

static void test_errors(void) {
    CHECK_STR(toml_as_json(STR_LIT("a = 1\na = 2\n")),
              STR_LIT("error: line 2: duplicate key 'a'"));
    CHECK_STR(toml_as_json(STR_LIT("[t]\n[t]\n")),
              STR_LIT("error: line 2: table [t] is defined twice"));
    CHECK_STR(toml_as_json(STR_LIT("d = 2026-12-15\n")),
              STR_LIT("error: line 1: dates and times are not supported"));
    CHECK_STR(toml_as_json(STR_LIT("n = 1__0\n")),
              STR_LIT("error: line 1: '_' in a number must be between two digits"));
    CHECK_STR(toml_as_json(STR_LIT("n = 012\n")), STR_LIT("error: line 1: invalid value '012'"));
    CHECK_STR(toml_as_json(STR_LIT("s = \"open\n")), STR_LIT("error: line 1: unterminated string"));
    CHECK_STR(toml_as_json(STR_LIT("a = 1 b = 2\n")),
              STR_LIT("error: line 1: expected the end of the line, found 'b'"));
    CHECK_STR(toml_as_json(STR_LIT("a = 1\n[a]\n")),
              STR_LIT("error: line 2: 'a' is already a value, not a table"));
    CHECK_STR(toml_as_json(STR_LIT("x = [1]\n[[x]]\n")),
              STR_LIT("error: line 2: 'x' is not an array of tables"));
}

int main(void) {
    arena_init(&arena, 64 * 1024);
    test_keys_values_and_comments();
    test_tables_and_arrays_of_tables();
    test_multi_line_values();
    test_windows_line_endings();
    test_escapes();
    test_errors();
    arena_free(&arena);
    return check_exit_code();
}
