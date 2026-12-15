/*
 * base/toml.c — a recursive-descent TOML parser producing a Value tree.
 *
 * A TOML document is a sequence of lines, each one blank, a comment, a table header
 * ("[a.b]" or "[[a.b]]") or a key/value pair. Headers move the "current table" that
 * key/value lines write into; dotted keys ("a.b = 1") and headers create the tables on their
 * path as needed. Values can span lines (arrays, multi-line strings), so the parser works on
 * the whole text with a position rather than line by line.
 *
 * Windows line endings are turned into "\n" before parsing, as tomllib does, so multi-line
 * strings come out the same on every system.
 */
#include "base/toml.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Arena *arena;
    Str text;
    size_t position;
    Value *root;
    Value *current_table;
    Vec header_tables;      /* Value *: tables opened by a [header], which cannot be opened again */
    Vec table_arrays;       /* Value *: arrays created by [[headers]], as opposed to [1, 2] arrays */
    Error *error;
} Parser;

static bool parse_value(Parser *parser, Value **result);

[[gnu::format(gnu_printf, 2, 3)]]
static bool fail(Parser *parser, const char *format, ...) {
    size_t line = 1;
    for (size_t i = 0; i < parser->position && i < parser->text.length; i++) {
        if (parser->text.data[i] == '\n') {
            line++;
        }
    }

    char reason[ERROR_MESSAGE_CAPACITY];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(reason, sizeof reason, format, arguments);
    va_end(arguments);
    error_set(parser->error, "line %zu: %s", line, reason);
    return false;
}

static bool at_end(const Parser *parser) {
    return parser->position >= parser->text.length;
}

static char peek(const Parser *parser) {
    return at_end(parser) ? '\0' : parser->text.data[parser->position];
}

static Str rest_of_text(const Parser *parser) {
    return str_slice(parser->text, parser->position, parser->text.length);
}

static bool consume_word(Parser *parser, Str word) {
    if (!str_starts_with(rest_of_text(parser), word)) {
        return false;
    }
    parser->position += word.length;
    return true;
}

/* Spaces and tabs only: in TOML a newline ends the key/value pair. */
static void skip_blanks(Parser *parser) {
    while (peek(parser) == ' ' || peek(parser) == '\t') {
        parser->position++;
    }
}

static void skip_comment(Parser *parser) {
    if (peek(parser) != '#') {
        return;
    }
    while (!at_end(parser) && peek(parser) != '\n') {
        parser->position++;
    }
}

/* Inside arrays, values may be spread over lines with comments between them. */
static void skip_blanks_comments_and_newlines(Parser *parser) {
    while (true) {
        skip_blanks(parser);
        skip_comment(parser);
        if (peek(parser) != '\n') {
            return;
        }
        parser->position++;
    }
}

static bool expect_line_end(Parser *parser) {
    skip_blanks(parser);
    skip_comment(parser);
    if (at_end(parser)) {
        return true;
    }
    if (peek(parser) != '\n') {
        return fail(parser, "expected the end of the line, found '%c'", peek(parser));
    }
    parser->position++;
    return true;
}

static bool contains(const Vec *values, const Value *wanted) {
    for (size_t i = 0; i < values->count; i++) {
        Value **value = vec_at(values, i);
        if (*value == wanted) {
            return true;
        }
    }
    return false;
}

static void remember(Vec *values, Value *value) {
    Value **slot = vec_push(values);
    *slot = value;
}

/* ---- Strings ---------------------------------------------------------------------------- */

/* \uXXXX or \UXXXXXXXX: the escape letter has been read, `digit_count` hex digits follow. */
static bool parse_unicode_escape(Parser *parser, int digit_count, StrBuilder *builder) {
    uint32_t code_point = 0;
    for (int i = 0; i < digit_count; i++) {
        char c = peek(parser);
        uint32_t digit;
        if (c >= '0' && c <= '9') {
            digit = (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            digit = (uint32_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            digit = (uint32_t)(c - 'A' + 10);
        } else {
            return fail(parser, "expected %d hex digits in a unicode escape", digit_count);
        }
        code_point = code_point * 16 + digit;
        parser->position++;
    }
    if (code_point > 0x10FFFF || (code_point >= 0xD800 && code_point <= 0xDFFF)) {
        return fail(parser, "unicode escape is not a valid character");
    }
    str_builder_append_utf8(builder, code_point);
    return true;
}

/* The backslash has been read. */
static bool parse_escape(Parser *parser, StrBuilder *builder) {
    char escape = peek(parser);
    parser->position++;
    switch (escape) {
    case 'b':  str_builder_append_char(builder, '\b'); return true;
    case 't':  str_builder_append_char(builder, '\t'); return true;
    case 'n':  str_builder_append_char(builder, '\n'); return true;
    case 'f':  str_builder_append_char(builder, '\f'); return true;
    case 'r':  str_builder_append_char(builder, '\r'); return true;
    case '"':  str_builder_append_char(builder, '"'); return true;
    case '\\': str_builder_append_char(builder, '\\'); return true;
    case 'u':  return parse_unicode_escape(parser, 4, builder);
    case 'U':  return parse_unicode_escape(parser, 8, builder);
    default:
        parser->position--;
        return fail(parser, "invalid escape '\\%c' in string", escape);
    }
}

static bool is_control_character(char c) {
    return ((unsigned char)c < 0x20 && c != '\t') || c == 0x7F;
}

/* A one-line string: "basic" (with escapes) or 'literal' (taken as written). */
static bool parse_single_line_string(Parser *parser, char quote, Str *result) {
    parser->position++;
    StrBuilder builder;
    str_builder_init(&builder, parser->arena);
    while (true) {
        char c = peek(parser);
        if (at_end(parser) || c == '\n') {
            return fail(parser, "unterminated string");
        }
        parser->position++;
        if (c == quote) {
            break;
        }
        if (is_control_character(c)) {
            parser->position--;
            return fail(parser, "control character inside a string");
        }
        if (c == '\\' && quote == '"') {
            if (!parse_escape(parser, &builder)) {
                return false;
            }
        } else {
            str_builder_append_char(&builder, c);
        }
    }
    *result = str_builder_result(&builder);
    return true;
}

/*
 * A string between triple quotes: """basic""" or '''literal'''. A newline right after the
 * opening quotes is dropped. In basic ones, a backslash at the end of a line removes the
 * newline and the whitespace that follows. Up to two quotes may sit right before the
 * closing three, so the run of quotes that ends the string can be four or five long.
 */
static bool parse_multi_line_string(Parser *parser, char quote, Str *result) {
    parser->position += 3;
    if (peek(parser) == '\n') {
        parser->position++;
    }
    StrBuilder builder;
    str_builder_init(&builder, parser->arena);

    while (true) {
        if (at_end(parser)) {
            return fail(parser, "unterminated multi-line string");
        }
        char c = peek(parser);
        if (c == quote) {
            size_t run = 0;
            while (peek(parser) == quote) {
                run++;
                parser->position++;
            }
            if (run < 3) {
                for (size_t i = 0; i < run; i++) {
                    str_builder_append_char(&builder, quote);
                }
                continue;
            }
            if (run > 5) {
                return fail(parser, "too many quotes at the end of a multi-line string");
            }
            for (size_t i = 3; i < run; i++) {
                str_builder_append_char(&builder, quote);
            }
            break;
        }

        parser->position++;
        if (c == '\\' && quote == '"') {
            size_t after_backslash = parser->position;
            skip_blanks(parser);
            if (peek(parser) == '\n') {
                while (peek(parser) == ' ' || peek(parser) == '\t' || peek(parser) == '\n') {
                    parser->position++;
                }
                continue;
            }
            parser->position = after_backslash;
            if (!parse_escape(parser, &builder)) {
                return false;
            }
        } else if (is_control_character(c) && c != '\n') {
            parser->position--;
            return fail(parser, "control character inside a string");
        } else {
            str_builder_append_char(&builder, c);
        }
    }
    *result = str_builder_result(&builder);
    return true;
}

static bool parse_string(Parser *parser, Str *result) {
    char quote = peek(parser);
    Str triple = quote == '"' ? STR_LIT("\"\"\"") : STR_LIT("'''");
    if (str_starts_with(rest_of_text(parser), triple)) {
        return parse_multi_line_string(parser, quote, result);
    }
    return parse_single_line_string(parser, quote, result);
}

/* ---- Keys and tables -------------------------------------------------------------------- */

static bool is_bare_key_character(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '-';
}

/* A key, possibly dotted: a.b, "quoted key".c, 'literal'. The parts go into `parts` (Str). */
static bool parse_key(Parser *parser, Vec *parts) {
    vec_init(parts, parser->arena, sizeof(Str));
    while (true) {
        skip_blanks(parser);
        Str *part = vec_push(parts);
        char c = peek(parser);
        if (c == '"' || c == '\'') {
            if (!parse_single_line_string(parser, c, part)) {
                return false;
            }
        } else {
            size_t start = parser->position;
            while (is_bare_key_character(peek(parser))) {
                parser->position++;
            }
            if (parser->position == start) {
                return fail(parser, "expected a key");
            }
            *part = str_slice(parser->text, start, parser->position);
        }
        skip_blanks(parser);
        if (peek(parser) != '.') {
            return true;
        }
        parser->position++;
    }
}

/* The table that `key` names inside `table`, created if it does not exist yet. Through an
   array of tables, the path continues in its last element, as the specification says. */
static bool descend(Parser *parser, Value *table, Str key, Value **child) {
    Value *existing = value_object_get(table, key);
    if (existing == nullptr) {
        *child = value_new_object(parser->arena);
        value_object_set(table, key, *child);
        return true;
    }
    if (existing->kind == VALUE_OBJECT) {
        *child = existing;
        return true;
    }
    if (existing->kind == VALUE_ARRAY && contains(&parser->table_arrays, existing)) {
        *child = value_array_at(existing, existing->items.count - 1);
        return true;
    }
    return fail(parser, "'%.*s' is already a value, not a table", STR_PRINT(key));
}

/* "[a.b]" makes a.b the current table; "[[a.b]]" adds a new table to the array a.b. */
static bool parse_header(Parser *parser) {
    bool is_array = consume_word(parser, STR_LIT("[["));
    if (!is_array) {
        parser->position++;
    }
    Vec parts;
    if (!parse_key(parser, &parts)) {
        return false;
    }
    if (!consume_word(parser, is_array ? STR_LIT("]]") : STR_LIT("]"))) {
        return fail(parser, "expected '%s' to close the table header", is_array ? "]]" : "]");
    }

    Value *table = parser->root;
    for (size_t i = 0; i + 1 < parts.count; i++) {
        if (!descend(parser, table, *(Str *)vec_at(&parts, i), &table)) {
            return false;
        }
    }
    Str name = *(Str *)vec_at(&parts, parts.count - 1);
    Value *existing = value_object_get(table, name);

    if (is_array) {
        if (existing == nullptr) {
            existing = value_new_array(parser->arena);
            value_object_set(table, name, existing);
            remember(&parser->table_arrays, existing);
        } else if (!contains(&parser->table_arrays, existing)) {
            return fail(parser, "'%.*s' is not an array of tables", STR_PRINT(name));
        }
        parser->current_table = value_new_object(parser->arena);
        value_array_push(existing, parser->current_table);
        return true;
    }

    if (existing == nullptr) {
        existing = value_new_object(parser->arena);
        value_object_set(table, name, existing);
    } else if (existing->kind != VALUE_OBJECT) {
        return fail(parser, "'%.*s' is already a value, not a table", STR_PRINT(name));
    } else if (contains(&parser->header_tables, existing)) {
        return fail(parser, "table [%.*s] is defined twice", STR_PRINT(name));
    }
    remember(&parser->header_tables, existing);
    parser->current_table = existing;
    return true;
}

/* key = value, written into `table`; a dotted key creates the tables on its way. */
static bool parse_key_value(Parser *parser, Value *table) {
    Vec parts;
    if (!parse_key(parser, &parts)) {
        return false;
    }
    if (peek(parser) != '=') {
        return fail(parser, "expected '=' after the key");
    }
    parser->position++;
    skip_blanks(parser);
    Value *value;
    if (!parse_value(parser, &value)) {
        return false;
    }

    for (size_t i = 0; i + 1 < parts.count; i++) {
        if (!descend(parser, table, *(Str *)vec_at(&parts, i), &table)) {
            return false;
        }
    }
    Str name = *(Str *)vec_at(&parts, parts.count - 1);
    if (value_object_get(table, name) != nullptr) {
        return fail(parser, "duplicate key '%.*s'", STR_PRINT(name));
    }
    value_object_set(table, name, value);
    return true;
}

/* ---- Other values ----------------------------------------------------------------------- */

static bool parse_array(Parser *parser, Value **result) {
    parser->position++;  /* '[' */
    Value *array = value_new_array(parser->arena);
    while (true) {
        skip_blanks_comments_and_newlines(parser);
        if (peek(parser) == ']') {
            parser->position++;
            break;
        }
        Value *item;
        if (!parse_value(parser, &item)) {
            return false;
        }
        value_array_push(array, item);
        skip_blanks_comments_and_newlines(parser);
        if (peek(parser) == ',') {
            parser->position++;
        } else if (peek(parser) != ']') {
            return fail(parser, "expected ',' or ']' in array");
        }
    }
    *result = array;
    return true;
}

/* { a = 1, b.c = "x" }: on one line, without a trailing comma (TOML 1.0). */
static bool parse_inline_table(Parser *parser, Value **result) {
    parser->position++;  /* '{' */
    Value *table = value_new_object(parser->arena);
    skip_blanks(parser);
    if (peek(parser) == '}') {
        parser->position++;
        *result = table;
        return true;
    }
    while (true) {
        if (!parse_key_value(parser, table)) {
            return false;
        }
        skip_blanks(parser);
        if (peek(parser) == '}') {
            parser->position++;
            break;
        }
        if (peek(parser) != ',') {
            return fail(parser, "expected ',' or '}' in inline table");
        }
        parser->position++;
    }
    *result = table;
    return true;
}

static bool is_digit_in_base(char c, int base) {
    switch (base) {
    case 2:  return c == '0' || c == '1';
    case 8:  return c >= '0' && c <= '7';
    case 10: return c >= '0' && c <= '9';
    default: return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    }
}

/* Copies the digits without the '_' separators, each of which must sit between two digits
   (1_000 is fine; _1, 1_, 1__0 and 1_.5 are not). The copy is '\0'-terminated for strtoll. */
static bool remove_underscores(Parser *parser, Str token, int base, char **digits) {
    char *copy = arena_alloc(parser->arena, token.length + 1);
    size_t length = 0;
    for (size_t i = 0; i < token.length; i++) {
        char c = token.data[i];
        if (c != '_') {
            copy[length++] = c;
            continue;
        }
        bool digit_before = i > 0 && is_digit_in_base(token.data[i - 1], base);
        bool digit_after = i + 1 < token.length && is_digit_in_base(token.data[i + 1], base);
        if (!digit_before || !digit_after) {
            return fail(parser, "'_' in a number must be between two digits");
        }
    }
    *digits = copy;
    return true;
}

/* [+-] digits [ "." digits ] [ (e|E) [+-] digits ], with a fraction, an exponent or both. */
static bool is_valid_float(const char *text) {
    const char *c = text;
    if (*c == '+' || *c == '-') {
        c++;
    }
    if (!is_digit_in_base(*c, 10)) {
        return false;
    }
    if (c[0] == '0' && is_digit_in_base(c[1], 10)) {
        return false;  /* no leading zeros */
    }
    while (is_digit_in_base(*c, 10)) {
        c++;
    }
    bool has_fraction_or_exponent = false;
    if (*c == '.') {
        c++;
        if (!is_digit_in_base(*c, 10)) {
            return false;
        }
        while (is_digit_in_base(*c, 10)) {
            c++;
        }
        has_fraction_or_exponent = true;
    }
    if (*c == 'e' || *c == 'E') {
        c++;
        if (*c == '+' || *c == '-') {
            c++;
        }
        if (!is_digit_in_base(*c, 10)) {
            return false;
        }
        while (is_digit_in_base(*c, 10)) {
            c++;
        }
        has_fraction_or_exponent = true;
    }
    return has_fraction_or_exponent && *c == '\0';
}

static bool is_valid_decimal_integer(const char *text) {
    const char *c = text;
    if (*c == '+' || *c == '-') {
        c++;
    }
    if (!is_digit_in_base(*c, 10) || (c[0] == '0' && c[1] != '\0')) {
        return false;
    }
    while (is_digit_in_base(*c, 10)) {
        c++;
    }
    return *c == '\0';
}

static bool is_number_character(char c) {
    return is_bare_key_character(c) || c == '+' || c == '.' || c == ':';
}

/* Integers (decimal, 0x, 0o, 0b), floats, inf and nan. Dates start like numbers, so they
   end up here too, and are refused. */
static bool parse_number(Parser *parser, Value **result) {
    size_t start = parser->position;
    while (is_number_character(peek(parser))) {
        parser->position++;
    }
    Str token = str_slice(parser->text, start, parser->position);
    if (token.length == 0) {
        return fail(parser, "expected a value");
    }

    Str unsigned_token = token.data[0] == '+' || token.data[0] == '-' ? str_slice(token, 1, token.length)
                                                                     : token;
    if (str_equal(unsigned_token, STR_LIT("inf")) || str_equal(unsigned_token, STR_LIT("nan"))) {
        double number = str_equal(unsigned_token, STR_LIT("inf")) ? INFINITY : NAN;
        *result = value_new_float(parser->arena, token.data[0] == '-' ? -number : number);
        return true;
    }

    bool looks_like_date = token.length >= 5 && is_digit_in_base(token.data[0], 10) &&
                           token.data[4] == '-';
    size_t colon;
    if (looks_like_date || str_find(token, STR_LIT(":"), &colon)) {
        parser->position = start;
        return fail(parser, "dates and times are not supported");
    }

    int base = 10;
    if (str_starts_with(token, STR_LIT("0x"))) {
        base = 16;
    } else if (str_starts_with(token, STR_LIT("0o"))) {
        base = 8;
    } else if (str_starts_with(token, STR_LIT("0b"))) {
        base = 2;
    }
    Str digits_part = base == 10 ? token : str_slice(token, 2, token.length);
    char *digits;
    if (!remove_underscores(parser, digits_part, base, &digits)) {
        return false;
    }

    errno = 0;
    char *end = digits;
    if (base != 10) {
        unsigned long long integer = strtoull(digits, &end, base);
        if (*digits == '\0' || *end != '\0' || *digits == '+' || *digits == '-') {
            parser->position = start;
            return fail(parser, "invalid number '%.*s'", STR_PRINT(token));
        }
        if (errno == ERANGE || integer > INT64_MAX) {
            return fail(parser, "integer '%.*s' does not fit in 64 bits", STR_PRINT(token));
        }
        *result = value_new_integer(parser->arena, (int64_t)integer);
    } else if (is_valid_decimal_integer(digits)) {
        long long integer = strtoll(digits, nullptr, 10);
        if (errno == ERANGE) {
            return fail(parser, "integer '%.*s' does not fit in 64 bits", STR_PRINT(token));
        }
        *result = value_new_integer(parser->arena, integer);
    } else if (is_valid_float(digits)) {
        *result = value_new_float(parser->arena, strtod(digits, nullptr));
    } else {
        parser->position = start;
        return fail(parser, "invalid value '%.*s'", STR_PRINT(token));
    }
    return true;
}

static bool parse_value(Parser *parser, Value **result) {
    char c = peek(parser);
    if (c == '"' || c == '\'') {
        Str string;
        if (!parse_string(parser, &string)) {
            return false;
        }
        *result = value_new_string(parser->arena, string);
        return true;
    }
    if (c == '[') {
        return parse_array(parser, result);
    }
    if (c == '{') {
        return parse_inline_table(parser, result);
    }
    if (consume_word(parser, STR_LIT("true"))) {
        *result = value_new_bool(parser->arena, true);
        return true;
    }
    if (consume_word(parser, STR_LIT("false"))) {
        *result = value_new_bool(parser->arena, false);
        return true;
    }
    return parse_number(parser, result);
}

/* ---- Document --------------------------------------------------------------------------- */

/* A copy without a UTF-8 byte order mark and with every "\r\n" turned into "\n". */
static Str normalize_line_endings(Arena *arena, Str text) {
    if (str_starts_with(text, STR_LIT("\xEF\xBB\xBF"))) {
        text = str_slice(text, 3, text.length);
    }
    char *copy = arena_alloc(arena, text.length);
    size_t length = 0;
    for (size_t i = 0; i < text.length; i++) {
        bool is_crlf = text.data[i] == '\r' && i + 1 < text.length && text.data[i + 1] == '\n';
        if (!is_crlf) {
            copy[length++] = text.data[i];
        }
    }
    return (Str){ copy, length };
}

bool toml_parse(Arena *arena, Str text, Value **result, Error *error) {
    Parser parser = {
        .arena = arena,
        .text = normalize_line_endings(arena, text),
        .root = value_new_object(arena),
        .error = error,
    };
    parser.current_table = parser.root;
    vec_init(&parser.header_tables, arena, sizeof(Value *));
    vec_init(&parser.table_arrays, arena, sizeof(Value *));

    while (true) {
        skip_blanks_comments_and_newlines(&parser);
        if (at_end(&parser)) {
            break;
        }
        bool ok = peek(&parser) == '['
                      ? parse_header(&parser)
                      : parse_key_value(&parser, parser.current_table);
        if (!ok || !expect_line_end(&parser)) {
            return false;
        }
    }
    *result = parser.root;
    return true;
}
