/*
 * base/json.c — a recursive-descent JSON parser and a writer that matches Python's output.
 *
 * The parser follows the grammar of RFC 8259 one function per construct (value, object,
 * array, string, number). It is strict: anything outside the standard is an error, because
 * requests come from another program and a lenient parser would hide its bugs.
 *
 * The writer's only subtle part is numbers with a fraction: Python writes the shortest
 * digits that read back as the same double, and switches to exponent notation outside
 * 1e-4 <= |x| < 1e16. write_float reproduces that.
 */
#include "base/json.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Deeper nesting than this is refused instead of overflowing the C stack. */
constexpr int JSON_MAX_DEPTH = 256;

typedef struct {
    Arena *arena;
    Str text;
    size_t position;
    int depth;
    Error *error;
} Parser;

static bool parse_value(Parser *parser, Value **result);

[[gnu::format(gnu_printf, 2, 3)]]
static bool fail(Parser *parser, const char *format, ...) {
    size_t line = 1;
    size_t column = 1;
    for (size_t i = 0; i < parser->position && i < parser->text.length; i++) {
        if (parser->text.data[i] == '\n') {
            line++;
            column = 1;
        } else {
            column++;
        }
    }

    char reason[ERROR_MESSAGE_CAPACITY];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(reason, sizeof reason, format, arguments);
    va_end(arguments);
    error_set(parser->error, "line %zu, column %zu: %s", line, column, reason);
    return false;
}

static bool at_end(const Parser *parser) {
    return parser->position >= parser->text.length;
}

static char peek(const Parser *parser) {
    return at_end(parser) ? '\0' : parser->text.data[parser->position];
}

static void skip_whitespace(Parser *parser) {
    while (!at_end(parser)) {
        char c = peek(parser);
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            break;
        }
        parser->position++;
    }
}

static bool consume_word(Parser *parser, Str word) {
    Str rest = str_slice(parser->text, parser->position, parser->text.length);
    if (!str_starts_with(rest, word)) {
        return false;
    }
    parser->position += word.length;
    return true;
}

/* Reads the four hex digits after "\u". */
static bool parse_hex4(Parser *parser, uint32_t *code_unit) {
    uint32_t result = 0;
    for (int i = 0; i < 4; i++) {
        char c = peek(parser);
        uint32_t digit;
        if (c >= '0' && c <= '9') {
            digit = (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            digit = (uint32_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            digit = (uint32_t)(c - 'A' + 10);
        } else {
            return fail(parser, "expected four hex digits after \\u");
        }
        result = result * 16 + digit;
        parser->position++;
    }
    *code_unit = result;
    return true;
}

/* A \u escape. Characters outside the Basic Multilingual Plane come as two escapes, a
   UTF-16 surrogate pair, which together make one code point. */
static bool parse_unicode_escape(Parser *parser, StrBuilder *builder) {
    uint32_t first;
    if (!parse_hex4(parser, &first)) {
        return false;
    }
    if (first < 0xD800 || first > 0xDFFF) {
        str_builder_append_utf8(builder, first);
        return true;
    }
    if (first > 0xDBFF || !consume_word(parser, STR_LIT("\\u"))) {
        return fail(parser, "unpaired UTF-16 surrogate in \\u escape");
    }
    uint32_t second;
    if (!parse_hex4(parser, &second)) {
        return false;
    }
    if (second < 0xDC00 || second > 0xDFFF) {
        return fail(parser, "unpaired UTF-16 surrogate in \\u escape");
    }
    str_builder_append_utf8(builder, 0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00));
    return true;
}

static bool parse_string(Parser *parser, Str *result) {
    assert(peek(parser) == '"');
    parser->position++;
    StrBuilder builder;
    str_builder_init(&builder, parser->arena);

    while (true) {
        if (at_end(parser)) {
            return fail(parser, "unterminated string");
        }
        char c = peek(parser);
        parser->position++;
        if (c == '"') {
            break;
        }
        if ((unsigned char)c < 0x20) {
            parser->position--;
            return fail(parser, "control character inside a string (it must be escaped)");
        }
        if (c != '\\') {
            str_builder_append_char(&builder, c);
            continue;
        }

        char escape = peek(parser);
        parser->position++;
        switch (escape) {
        case '"':  str_builder_append_char(&builder, '"'); break;
        case '\\': str_builder_append_char(&builder, '\\'); break;
        case '/':  str_builder_append_char(&builder, '/'); break;
        case 'b':  str_builder_append_char(&builder, '\b'); break;
        case 'f':  str_builder_append_char(&builder, '\f'); break;
        case 'n':  str_builder_append_char(&builder, '\n'); break;
        case 'r':  str_builder_append_char(&builder, '\r'); break;
        case 't':  str_builder_append_char(&builder, '\t'); break;
        case 'u':
            if (!parse_unicode_escape(parser, &builder)) {
                return false;
            }
            break;
        default:
            parser->position--;
            return fail(parser, "invalid escape '\\%c' in string", escape);
        }
    }

    *result = str_builder_result(&builder);
    return true;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/* number = [ "-" ] int [ frac ] [ exp ]. Without a fraction or exponent it is an integer,
   kept exact up to the full unsigned 64-bit range; otherwise it is a double. */
static bool parse_number(Parser *parser, Value **result) {
    size_t start = parser->position;
    bool negative = peek(parser) == '-';
    if (negative) {
        parser->position++;
    }
    if (peek(parser) == '0') {
        parser->position++;
    } else if (is_digit(peek(parser))) {
        while (is_digit(peek(parser))) {
            parser->position++;
        }
    } else {
        return fail(parser, "expected a digit");
    }

    bool is_integer = true;
    if (peek(parser) == '.') {
        is_integer = false;
        parser->position++;
        if (!is_digit(peek(parser))) {
            return fail(parser, "expected a digit after the decimal point");
        }
        while (is_digit(peek(parser))) {
            parser->position++;
        }
    }
    if (peek(parser) == 'e' || peek(parser) == 'E') {
        is_integer = false;
        parser->position++;
        if (peek(parser) == '+' || peek(parser) == '-') {
            parser->position++;
        }
        if (!is_digit(peek(parser))) {
            return fail(parser, "expected a digit in the exponent");
        }
        while (is_digit(peek(parser))) {
            parser->position++;
        }
    }

    /* strtoll and friends need a '\0' at the end, which the text does not have. */
    char *digits = str_to_cstr(parser->arena, str_slice(parser->text, start, parser->position));
    errno = 0;
    if (!is_integer) {
        *result = value_new_float(parser->arena, strtod(digits, nullptr));
        return true;
    }
    long long signed_integer = negative ? strtoll(digits, nullptr, 10) : 0;
    unsigned long long unsigned_integer = negative ? 0 : strtoull(digits, nullptr, 10);
    if (errno == ERANGE) {
        parser->position = start;
        return fail(parser, "integer does not fit in 64 bits");
    }
    *result = negative ? value_new_integer(parser->arena, signed_integer)
                       : value_new_unsigned(parser->arena, unsigned_integer);
    return true;
}

static bool parse_array(Parser *parser, Value **result) {
    parser->position++;  /* '[' */
    Value *array = value_new_array(parser->arena);
    skip_whitespace(parser);
    if (peek(parser) == ']') {
        parser->position++;
        *result = array;
        return true;
    }

    while (true) {
        Value *item;
        if (!parse_value(parser, &item)) {
            return false;
        }
        value_array_push(array, item);
        skip_whitespace(parser);
        if (peek(parser) == ']') {
            parser->position++;
            break;
        }
        if (peek(parser) != ',') {
            return fail(parser, "expected ',' or ']' in array");
        }
        parser->position++;
    }
    *result = array;
    return true;
}

static bool parse_object(Parser *parser, Value **result) {
    parser->position++;  /* '{' */
    Value *object = value_new_object(parser->arena);
    skip_whitespace(parser);
    if (peek(parser) == '}') {
        parser->position++;
        *result = object;
        return true;
    }

    while (true) {
        skip_whitespace(parser);
        if (peek(parser) != '"') {
            return fail(parser, "expected a string as object key");
        }
        Str key;
        if (!parse_string(parser, &key)) {
            return false;
        }
        skip_whitespace(parser);
        if (peek(parser) != ':') {
            return fail(parser, "expected ':' after an object key");
        }
        parser->position++;

        Value *member;
        if (!parse_value(parser, &member)) {
            return false;
        }
        value_object_set(object, key, member);  /* a repeated key keeps the last value */

        skip_whitespace(parser);
        if (peek(parser) == '}') {
            parser->position++;
            break;
        }
        if (peek(parser) != ',') {
            return fail(parser, "expected ',' or '}' in object");
        }
        parser->position++;
    }
    *result = object;
    return true;
}

static bool parse_value(Parser *parser, Value **result) {
    skip_whitespace(parser);
    if (parser->depth == JSON_MAX_DEPTH) {
        return fail(parser, "nesting deeper than %d levels", JSON_MAX_DEPTH);
    }

    char c = peek(parser);
    bool ok;
    parser->depth++;
    if (c == '{') {
        ok = parse_object(parser, result);
    } else if (c == '[') {
        ok = parse_array(parser, result);
    } else if (c == '"') {
        Str string;
        ok = parse_string(parser, &string);
        *result = value_new_string(parser->arena, string);
    } else if (c == '-' || is_digit(c)) {
        ok = parse_number(parser, result);
    } else if (consume_word(parser, STR_LIT("true"))) {
        *result = value_new_bool(parser->arena, true);
        ok = true;
    } else if (consume_word(parser, STR_LIT("false"))) {
        *result = value_new_bool(parser->arena, false);
        ok = true;
    } else if (consume_word(parser, STR_LIT("null"))) {
        *result = value_new_null(parser->arena);
        ok = true;
    } else {
        ok = at_end(parser) ? fail(parser, "unexpected end of input, expected a value")
                            : fail(parser, "unexpected character '%c', expected a value", c);
    }
    parser->depth--;
    return ok;
}

bool json_parse(Arena *arena, Str text, Value **result, Error *error) {
    Parser parser = { .arena = arena, .text = text, .error = error };
    if (!parse_value(&parser, result)) {
        return false;
    }
    skip_whitespace(&parser);
    if (!at_end(&parser)) {
        return fail(&parser, "unexpected text after the JSON value");
    }
    return true;
}

/* ---- Writing ---------------------------------------------------------------------------- */

static void write_string(StrBuilder *builder, Str string) {
    str_builder_append_char(builder, '"');
    for (size_t i = 0; i < string.length; i++) {
        char c = string.data[i];
        switch (c) {
        case '"':  str_builder_append(builder, STR_LIT("\\\"")); break;
        case '\\': str_builder_append(builder, STR_LIT("\\\\")); break;
        case '\n': str_builder_append(builder, STR_LIT("\\n")); break;
        case '\r': str_builder_append(builder, STR_LIT("\\r")); break;
        case '\t': str_builder_append(builder, STR_LIT("\\t")); break;
        case '\b': str_builder_append(builder, STR_LIT("\\b")); break;
        case '\f': str_builder_append(builder, STR_LIT("\\f")); break;
        default:
            if ((unsigned char)c < 0x20) {
                str_builder_append_format(builder, "\\u%04x", (unsigned)c);
            } else {
                str_builder_append_char(builder, c);
            }
        }
    }
    str_builder_append_char(builder, '"');
}

/*
 * Python's repr of a float: the fewest significant digits that convert back to the same
 * double, written plainly when the decimal exponent is in [-4, 16) and as d.ddde+XX
 * otherwise, always with a ".0" or an exponent so it reads back as a float.
 */
static void write_float(StrBuilder *builder, double number) {
    if (isnan(number)) {
        str_builder_append(builder, STR_LIT("NaN"));
        return;
    }
    if (isinf(number)) {
        str_builder_append(builder, number < 0 ? STR_LIT("-Infinity") : STR_LIT("Infinity"));
        return;
    }

    /* Find the shortest "%.*e" form that reads back exactly: "d.ddde±XX". */
    char scientific[40];
    for (int precision = 0; precision < 17; precision++) {
        snprintf(scientific, sizeof scientific, "%.*e", precision, number);
        if (strtod(scientific, nullptr) == number) {
            break;
        }
    }

    char *cursor = scientific;
    if (*cursor == '-') {
        str_builder_append_char(builder, '-');
        cursor++;
    }
    char digits[20];
    size_t digit_count = 0;
    while (*cursor != 'e') {
        if (*cursor != '.') {
            digits[digit_count++] = *cursor;
        }
        cursor++;
    }
    int exponent = atoi(cursor + 1);
    while (digit_count > 1 && digits[digit_count - 1] == '0') {
        digit_count--;
    }

    if (exponent < -4 || exponent >= 16) {
        str_builder_append_char(builder, digits[0]);
        if (digit_count > 1) {
            str_builder_append_char(builder, '.');
            str_builder_append(builder, (Str){ digits + 1, digit_count - 1 });
        }
        str_builder_append_format(builder, "e%c%02d", exponent < 0 ? '-' : '+', abs(exponent));
    } else if (exponent < 0) {
        str_builder_append(builder, STR_LIT("0."));
        for (int i = -1; i > exponent; i--) {
            str_builder_append_char(builder, '0');
        }
        str_builder_append(builder, (Str){ digits, digit_count });
    } else {
        size_t integer_digits = (size_t)exponent + 1;
        for (size_t i = 0; i < integer_digits; i++) {
            str_builder_append_char(builder, i < digit_count ? digits[i] : '0');
        }
        str_builder_append_char(builder, '.');
        if (digit_count > integer_digits) {
            str_builder_append(builder, (Str){ digits + integer_digits, digit_count - integer_digits });
        } else {
            str_builder_append_char(builder, '0');
        }
    }
}

static void write_newline(StrBuilder *builder, int indent, int depth) {
    str_builder_append_char(builder, '\n');
    for (int i = 0; i < indent * depth; i++) {
        str_builder_append_char(builder, ' ');
    }
}

/* A negative indent writes compact JSON (json_write_compact). */
static constexpr int COMPACT = -1;

/* What goes between items: ", " on one line ("," when compact), or "," and a new indented
   line. */
static void write_separator(StrBuilder *builder, int indent, int depth, bool is_first) {
    if (indent <= 0) {
        if (!is_first) {
            str_builder_append(builder, indent == COMPACT ? STR_LIT(",") : STR_LIT(", "));
        }
        return;
    }
    if (!is_first) {
        str_builder_append_char(builder, ',');
    }
    write_newline(builder, indent, depth);
}

static void write_value(StrBuilder *builder, const Value *value, int indent, int depth) {
    switch (value->kind) {
    case VALUE_NULL:
        str_builder_append(builder, STR_LIT("null"));
        break;
    case VALUE_BOOL:
        str_builder_append(builder, value->boolean ? STR_LIT("true") : STR_LIT("false"));
        break;
    case VALUE_INTEGER:
        if (value->is_unsigned) {
            str_builder_append_format(builder, "%llu", (unsigned long long)(uint64_t)value->integer);
        } else {
            str_builder_append_format(builder, "%lld", (long long)value->integer);
        }
        break;
    case VALUE_FLOAT:
        write_float(builder, value->number);
        break;
    case VALUE_STRING:
        write_string(builder, value->string);
        break;
    case VALUE_ARRAY:
        str_builder_append_char(builder, '[');
        for (size_t i = 0; i < value->items.count; i++) {
            write_separator(builder, indent, depth + 1, i == 0);
            write_value(builder, value_array_at(value, i), indent, depth + 1);
        }
        if (indent > 0 && value->items.count > 0) {
            write_newline(builder, indent, depth);
        }
        str_builder_append_char(builder, ']');
        break;
    case VALUE_OBJECT:
        str_builder_append_char(builder, '{');
        for (size_t i = 0; i < value->members.count; i++) {
            const ValueMember *member = vec_at(&value->members, i);
            write_separator(builder, indent, depth + 1, i == 0);
            write_string(builder, member->key);
            str_builder_append(builder, indent == COMPACT ? STR_LIT(":") : STR_LIT(": "));
            write_value(builder, member->value, indent, depth + 1);
        }
        if (indent > 0 && value->members.count > 0) {
            write_newline(builder, indent, depth);
        }
        str_builder_append_char(builder, '}');
        break;
    }
}

void json_write(StrBuilder *builder, const Value *value, int indent) {
    write_value(builder, value, indent, 0);
}

void json_write_compact(StrBuilder *builder, const Value *value) {
    write_value(builder, value, COMPACT, 0);
}
