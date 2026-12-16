/*
 * tests/test_json.c — parsing, writing in Python's format, and error messages.
 *
 * The broad comparison with Python's json module is in tests/test_core_base.py, which runs
 * value_tool over many documents; these tests pin down the individual rules.
 */
#include <math.h>
#include <string.h>

#include "base/json.h"
#include "tests/check.h"

static Arena arena;

/* Parses `text` and writes it back with the given indent. */
static Str round_trip(Str text, int indent) {
    Value *value;
    Error error;
    if (!json_parse(&arena, text, &value, &error)) {
        return str_format(&arena, "error: %s", error.message);
    }
    StrBuilder builder;
    str_builder_init(&builder, &arena);
    json_write(&builder, value, indent);
    return str_builder_result(&builder);
}

static Str compact(Str text) {
    Value *value;
    Error error;
    if (!json_parse(&arena, text, &value, &error)) {
        return str_format(&arena, "error: %s", error.message);
    }
    StrBuilder builder;
    str_builder_init(&builder, &arena);
    json_write_compact(&builder, value);
    return str_builder_result(&builder);
}

static Str float_text(double number) {
    StrBuilder builder;
    str_builder_init(&builder, &arena);
    json_write(&builder, value_new_float(&arena, number), 0);
    return str_builder_result(&builder);
}

static Str parse_error(Str text) {
    Value *value;
    Error error;
    if (json_parse(&arena, text, &value, &error)) {
        return STR_LIT("(parsed without error)");
    }
    return str_copy(&arena, str_from_cstr(error.message));
}

static void test_one_line_output_matches_python(void) {
    CHECK_STR(round_trip(STR_LIT("{\"a\":1,\"b\":[true,false,null],\"c\":{}}"), 0),
              STR_LIT("{\"a\": 1, \"b\": [true, false, null], \"c\": {}}"));
    CHECK_STR(round_trip(STR_LIT(" [ ] "), 0), STR_LIT("[]"));
    CHECK_STR(round_trip(STR_LIT("-12"), 0), STR_LIT("-12"));
}

static void test_indented_output_matches_python(void) {
    CHECK_STR(round_trip(STR_LIT("{\"a\":[1,2],\"b\":{},\"c\":[]}"), 2),
              STR_LIT("{\n  \"a\": [\n    1,\n    2\n  ],\n  \"b\": {},\n  \"c\": []\n}"));
}

static void test_member_order_and_repeated_keys(void) {
    CHECK_STR(round_trip(STR_LIT("{\"z\":1,\"a\":2,\"z\":3}"), 0),
              STR_LIT("{\"z\": 3, \"a\": 2}"));
}

static void test_strings_and_escapes(void) {
    CHECK_STR(round_trip(STR_LIT("\"tab\\there \\\"q\\\" \\\\ \\/ \\u00e9 \\ud83d\\ude00\""), 0),
              STR_LIT("\"tab\\there \\\"q\\\" \\\\ / \xC3\xA9 \xF0\x9F\x98\x80\""));
    /* Python leaves non-ASCII as is (ensure_ascii=False) and escapes control characters. */
    CHECK_STR(round_trip(STR_LIT("\"\\u0001\\b\\f\\n\\r\""), 0),
              STR_LIT("\"\\u0001\\b\\f\\n\\r\""));
}

static void test_integers_up_to_unsigned_64_bits(void) {
    CHECK_STR(round_trip(STR_LIT("18446744073709551615"), 0), STR_LIT("18446744073709551615"));
    CHECK_STR(round_trip(STR_LIT("-9223372036854775808"), 0), STR_LIT("-9223372036854775808"));
    CHECK_STR(parse_error(STR_LIT("18446744073709551616")),
              STR_LIT("line 1, column 1: integer does not fit in 64 bits"));
}

static void test_floats_like_python_repr(void) {
    CHECK_STR(float_text(1.0), STR_LIT("1.0"));
    CHECK_STR(float_text(0.1), STR_LIT("0.1"));
    CHECK_STR(float_text(-0.0), STR_LIT("-0.0"));
    CHECK_STR(float_text(1.5e-5), STR_LIT("1.5e-05"));
    CHECK_STR(float_text(0.0001), STR_LIT("0.0001"));
    CHECK_STR(float_text(1e16), STR_LIT("1e+16"));
    CHECK_STR(float_text(1234567890123456.0), STR_LIT("1234567890123456.0"));
    CHECK_STR(float_text(123456789012345678.0), STR_LIT("1.2345678901234568e+17"));
    CHECK_STR(float_text(3.14159), STR_LIT("3.14159"));
    CHECK_STR(float_text(1e300), STR_LIT("1e+300"));
    CHECK_STR(float_text(INFINITY), STR_LIT("Infinity"));
    CHECK_STR(float_text(NAN), STR_LIT("NaN"));
    CHECK_STR(round_trip(STR_LIT("2.50"), 0), STR_LIT("2.5"));
    CHECK_STR(round_trip(STR_LIT("1E3"), 0), STR_LIT("1000.0"));
}

/* json.dumps(value, ensure_ascii=False, separators=(",", ":")) */
static void test_compact_output_matches_python(void) {
    CHECK_STR(compact(STR_LIT("{\"a\": 1, \"b\": [true, false, null, 2.5], \"c\": {}, \"d\": []}")),
              STR_LIT("{\"a\":1,\"b\":[true,false,null,2.5],\"c\":{},\"d\":[]}"));
    CHECK_STR(compact(STR_LIT("[\"x, y\", {\"k\": \"a: b\"}]")),
              STR_LIT("[\"x, y\",{\"k\":\"a: b\"}]"));
    CHECK_STR(compact(STR_LIT(" 3.0 ")), STR_LIT("3.0"));
}

static void test_errors_say_where(void) {
    CHECK_STR(parse_error(STR_LIT("{\"a\" 1}")),
              STR_LIT("line 1, column 6: expected ':' after an object key"));
    CHECK_STR(parse_error(STR_LIT("[1,\n 2,\n x]")),
              STR_LIT("line 3, column 2: unexpected character 'x', expected a value"));
    CHECK_STR(parse_error(STR_LIT("\"open")), STR_LIT("line 1, column 6: unterminated string"));
    CHECK_STR(parse_error(STR_LIT("[1,]")),
              STR_LIT("line 1, column 4: unexpected character ']', expected a value"));
    CHECK_STR(parse_error(STR_LIT("01")),
              STR_LIT("line 1, column 2: unexpected text after the JSON value"));
    CHECK_STR(parse_error(STR_LIT("")),
              STR_LIT("line 1, column 1: unexpected end of input, expected a value"));
    CHECK_STR(parse_error(STR_LIT("\"\\ud800\"")),
              STR_LIT("line 1, column 8: unpaired UTF-16 surrogate in \\u escape"));
}

static void test_nesting_limit(void) {
    char deep[600];
    memset(deep, '[', sizeof deep);
    Str error = parse_error((Str){ deep, sizeof deep });
    CHECK(str_ends_with(error, STR_LIT("nesting deeper than 256 levels")));
}

int main(void) {
    arena_init(&arena, 64 * 1024);
    test_one_line_output_matches_python();
    test_indented_output_matches_python();
    test_member_order_and_repeated_keys();
    test_strings_and_escapes();
    test_integers_up_to_unsigned_64_bits();
    test_floats_like_python_repr();
    test_compact_output_matches_python();
    test_errors_say_where();
    test_nesting_limit();
    arena_free(&arena);
    return check_exit_code();
}
