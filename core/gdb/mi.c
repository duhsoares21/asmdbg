/*
 * gdb/mi.c — parsing GDB/MI records. See mi.h.
 *
 * The parser works on the line as bytes. Escapes in C strings follow gdb's printer: \n \t
 * \r \" \\ \e, and up to three octal digits for a raw byte (gdb writes non-ASCII bytes of
 * UTF-8 text that way, so the bytes are put back as they were).
 */
#include "gdb/mi.h"

#include <string.h>

#include "base/map.h"

typedef struct {
    Arena *arena;
    Str text;
    size_t at;
    bool failed;
} Parser;

static char peek(const Parser *parser) {
    return parser->at < parser->text.length ? parser->text.data[parser->at] : '\0';
}

static bool at_end(const Parser *parser) {
    return parser->at >= parser->text.length;
}

/* ------------------------------------------------------------------ C strings */

static bool is_octal(char c) {
    return c >= '0' && c <= '7';
}

/* A C string starting at the opening quote; false when it has no closing quote. */
static bool parse_cstring(Parser *parser, Str *result) {
    StrBuilder out;
    str_builder_init(&out, parser->arena);
    parser->at += 1;
    while (!at_end(parser)) {
        char c = parser->text.data[parser->at];
        if (c == '"') {
            parser->at += 1;
            *result = str_builder_result(&out);
            return true;
        }
        if (c != '\\' || parser->at + 1 >= parser->text.length) {
            str_builder_append_char(&out, c);
            parser->at += 1;
            continue;
        }
        char next = parser->text.data[parser->at + 1];
        if (is_octal(next)) {
            size_t j = parser->at + 1;
            int value = 0;
            while (j < parser->text.length && j < parser->at + 4 && is_octal(parser->text.data[j])) {
                value = value * 8 + (parser->text.data[j] - '0');
                j += 1;
            }
            str_builder_append_char(&out, (char)value);
            parser->at = j;
            continue;
        }
        switch (next) {
        case 'n': str_builder_append_char(&out, '\n'); break;
        case 't': str_builder_append_char(&out, '\t'); break;
        case 'r': str_builder_append_char(&out, '\r'); break;
        case 'e': str_builder_append_char(&out, '\x1b'); break;
        default: str_builder_append_char(&out, next); break;   /* \" \\ and the rest */
        }
        parser->at += 2;
    }
    return false;
}

/* ------------------------------------------------------------------ values */

static Value *parse_value(Parser *parser);

/* `name=`: everything up to the next '='. */
static bool parse_name(Parser *parser, Str *name) {
    size_t start = parser->at;
    while (!at_end(parser) && peek(parser) != '=') {
        parser->at += 1;
    }
    if (at_end(parser)) {
        return false;
    }
    *name = str_slice(parser->text, start, parser->at);
    parser->at += 1;
    return true;
}

static Value *fail(Parser *parser) {
    parser->failed = true;
    return nullptr;
}

/* {name=value,...} */
static Value *parse_tuple(Parser *parser) {
    Value *tuple = value_new_object(parser->arena);
    parser->at += 1;
    if (peek(parser) == '}') {
        parser->at += 1;
        return tuple;
    }
    for (;;) {
        Str name;
        Value *value;
        if (!parse_name(parser, &name) || (value = parse_value(parser)) == nullptr) {
            return fail(parser);
        }
        value_object_set(tuple, name, value);
        if (peek(parser) == ',') {
            parser->at += 1;
        } else if (peek(parser) == '}') {
            parser->at += 1;
            return tuple;
        } else {
            return fail(parser);
        }
    }
}

/* [value,...] or [name=value,...]; each pair becomes a one-member object. */
static Value *parse_list(Parser *parser) {
    Value *list = value_new_array(parser->arena);
    parser->at += 1;
    if (peek(parser) == ']') {
        parser->at += 1;
        return list;
    }
    for (;;) {
        char c = peek(parser);
        Value *item;
        if (c == '"' || c == '{' || c == '[') {
            item = parse_value(parser);
        } else {
            Str name;
            Value *value;
            if (!parse_name(parser, &name) || (value = parse_value(parser)) == nullptr) {
                return fail(parser);
            }
            item = value_new_object(parser->arena);
            value_object_set(item, name, value);
        }
        if (item == nullptr) {
            return fail(parser);
        }
        value_array_push(list, item);
        if (peek(parser) == ',') {
            parser->at += 1;
        } else if (peek(parser) == ']') {
            parser->at += 1;
            return list;
        } else {
            return fail(parser);
        }
    }
}

static Value *parse_value(Parser *parser) {
    switch (peek(parser)) {
    case '"': {
        Str text;
        if (!parse_cstring(parser, &text)) {
            return fail(parser);
        }
        return value_new_string(parser->arena, text);
    }
    case '{':
        return parse_tuple(parser);
    case '[':
        return parse_list(parser);
    default:
        return fail(parser);
    }
}

/* The results after the class: name=value pairs; a name given twice gathers its values in
   an array. */
static Value *parse_results(Parser *parser) {
    Value *results = value_new_object(parser->arena);
    Map repeated;                       /* names already turned into arrays */
    map_init(&repeated, parser->arena);
    while (!at_end(parser)) {
        Str name;
        Value *value;
        if (!parse_name(parser, &name) || (value = parse_value(parser)) == nullptr) {
            return fail(parser);
        }
        Value *existing = value_object_get(results, name);
        if (map_get(&repeated, name) != nullptr) {
            value_array_push(existing, value);
        } else if (existing != nullptr) {
            Value *array = value_new_array(parser->arena);
            value_array_push(array, existing);
            value_array_push(array, value);
            value_object_set(results, name, array);
            map_put(&repeated, name, array);
        } else {
            value_object_set(results, name, value);
        }
        if (peek(parser) == ',') {
            parser->at += 1;
        }
    }
    return results;
}

/* ------------------------------------------------------------------ records */

static MiRecord program_text(Arena *arena, Str line) {
    Str text = str_format(arena, "%.*s\n", STR_PRINT(line));
    return (MiRecord){ .kind = MI_TARGET, .data = value_new_object(arena), .text = text };
}

bool mi_parse_line(Arena *arena, Str line, MiRecord *record) {
    while (line.length > 0 && (line.data[line.length - 1] == '\n'
                               || line.data[line.length - 1] == '\r')) {
        line.length -= 1;
    }
    if (line.length == 0 || str_starts_with(line, STR_LIT("(gdb)"))) {
        return false;
    }
    size_t digits = 0;
    uint64_t token = 0;
    while (digits < line.length && line.data[digits] >= '0' && line.data[digits] <= '9') {
        token = token * 10 + (uint64_t)(line.data[digits] - '0');
        digits += 1;
    }
    if (digits == line.length) {
        return false;
    }
    MiKind kind;
    switch (line.data[digits]) {
    case '^': kind = MI_RESULT; break;
    case '*': kind = MI_EXEC; break;
    case '=': kind = MI_NOTIFY; break;
    case '+': kind = MI_STATUS; break;
    case '~': kind = MI_CONSOLE; break;
    case '@': kind = MI_TARGET; break;
    case '&': kind = MI_LOG; break;
    default:
        *record = program_text(arena, line);
        return true;
    }
    *record = (MiRecord){ .kind = kind, .has_token = digits > 0, .token = token,
                          .data = value_new_object(arena) };
    Str body = str_slice(line, digits + 1, line.length);
    if (kind == MI_CONSOLE || kind == MI_TARGET || kind == MI_LOG) {
        Parser parser = { arena, body, 0, false };
        if (body.length == 0 || body.data[0] != '"' || !parse_cstring(&parser, &record->text)) {
            record->text = body;
        }
        return true;
    }
    size_t comma = 0;
    while (comma < body.length && body.data[comma] != ',') {
        comma += 1;
    }
    record->class_name = str_slice(body, 0, comma);
    if (comma + 1 < body.length) {
        Parser parser = { arena, str_slice(body, comma + 1, body.length), 0, false };
        Value *results = parse_results(&parser);
        if (results == nullptr) {
            *record = program_text(arena, line);
            return true;
        }
        record->data = results;
    }
    return true;
}

Str mi_kind_name(MiKind kind) {
    switch (kind) {
    case MI_RESULT: return STR_LIT("result");
    case MI_EXEC: return STR_LIT("exec");
    case MI_NOTIFY: return STR_LIT("notify");
    case MI_STATUS: return STR_LIT("status");
    case MI_CONSOLE: return STR_LIT("console");
    case MI_TARGET: return STR_LIT("target");
    case MI_LOG: return STR_LIT("log");
    case MI_EXIT: return STR_LIT("exit");
    }
    return STR_LIT("?");
}

/* ------------------------------------------------------------------ helpers for callers */

Str mi_quote(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    str_builder_append_char(&out, '"');
    for (size_t i = 0; i < text.length; i++) {
        if (text.data[i] == '\\' || text.data[i] == '"') {
            str_builder_append_char(&out, '\\');
        }
        str_builder_append_char(&out, text.data[i]);
    }
    str_builder_append_char(&out, '"');
    return str_builder_result(&out);
}

Value *mi_member(const Value *object, const char *name) {
    if (object == nullptr || object->kind != VALUE_OBJECT) {
        return nullptr;
    }
    return value_object_get(object, str_from_cstr(name));
}

Str mi_string(const Value *object, const char *name) {
    const Value *member = mi_member(object, name);
    return member != nullptr && member->kind == VALUE_STRING ? member->string : (Str){ 0 };
}

static bool parse_digits(Str text, int base, uint64_t *value) {
    if (text.length == 0) {
        return false;
    }
    uint64_t result = 0;
    for (size_t i = 0; i < text.length; i++) {
        char c = text.data[i];
        int digit = c >= '0' && c <= '9' ? c - '0'
                    : c >= 'a' && c <= 'f' ? c - 'a' + 10
                    : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
        if (digit >= base) {
            return false;
        }
        result = result * (uint64_t)base + (uint64_t)digit;
    }
    *value = result;
    return true;
}

bool mi_number(Str text, uint64_t *value) {
    bool is_hex = text.length > 2 && text.data[0] == '0' && (text.data[1] | 0x20) == 'x';
    if (is_hex && parse_digits(str_slice(text, 2, text.length), 16, value)) {
        return true;
    }
    if (!is_hex && (text.length == 1 || (text.length > 1 && text.data[0] != '0'))
        && parse_digits(text, 10, value)) {
        return true;
    }
    if (!is_hex) {
        return false;
    }
    /* "0x401000 <main+4>": the hex number at the start. */
    size_t end = 2;
    while (end < text.length && parse_digits(str_slice(text, end, end + 1), 16, &(uint64_t){ 0 })) {
        end += 1;
    }
    return end > 2 && parse_digits(str_slice(text, 2, end), 16, value);
}
