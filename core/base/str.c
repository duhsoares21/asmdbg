/*
 * base/str.c — operations on Str views and the StrBuilder.
 */
#include "base/str.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

Str str_from_cstr(const char *cstr) {
    return (Str){ cstr, strlen(cstr) };
}

bool str_equal(Str a, Str b) {
    return a.length == b.length && (a.length == 0 || memcmp(a.data, b.data, a.length) == 0);
}

bool str_starts_with(Str text, Str prefix) {
    return text.length >= prefix.length && str_equal(str_slice(text, 0, prefix.length), prefix);
}

bool str_ends_with(Str text, Str suffix) {
    return text.length >= suffix.length &&
           str_equal(str_slice(text, text.length - suffix.length, text.length), suffix);
}

Str str_slice(Str text, size_t begin, size_t end) {
    assert(begin <= end && end <= text.length);
    return (Str){ text.data + begin, end - begin };
}

bool str_find(Str text, Str needle, size_t *index) {
    if (needle.length > text.length) {
        return false;
    }
    for (size_t position = 0; position + needle.length <= text.length; position++) {
        if (str_equal(str_slice(text, position, position + needle.length), needle)) {
            *index = position;
            return true;
        }
    }
    return false;
}

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

Str str_trim(Str text) {
    size_t begin = 0;
    size_t end = text.length;
    while (begin < end && is_space(text.data[begin])) {
        begin++;
    }
    while (end > begin && is_space(text.data[end - 1])) {
        end--;
    }
    return str_slice(text, begin, end);
}

Str str_copy(Arena *arena, Str text) {
    char *copy = arena_alloc(arena, text.length);
    if (text.length > 0) {
        memcpy(copy, text.data, text.length);
    }
    return (Str){ copy, text.length };
}

char *str_to_cstr(Arena *arena, Str text) {
    char *cstr = arena_alloc(arena, text.length + 1);  /* zeroed, so the '\0' is already there */
    if (text.length > 0) {
        memcpy(cstr, text.data, text.length);
    }
    return cstr;
}

void str_builder_init(StrBuilder *builder, Arena *arena) {
    *builder = (StrBuilder){ .arena = arena };
}

static void reserve(StrBuilder *builder, size_t extra) {
    size_t needed = builder->length + extra;
    if (needed <= builder->capacity) {
        return;
    }
    size_t capacity = builder->capacity == 0 ? 64 : builder->capacity;
    while (capacity < needed) {
        capacity *= 2;
    }
    builder->data = arena_grow(builder->arena, builder->data, builder->capacity, capacity);
    builder->capacity = capacity;
}

void str_builder_append(StrBuilder *builder, Str text) {
    if (text.length == 0) {
        return;
    }
    reserve(builder, text.length);
    memcpy(builder->data + builder->length, text.data, text.length);
    builder->length += text.length;
}

void str_builder_append_char(StrBuilder *builder, char c) {
    reserve(builder, 1);
    builder->data[builder->length] = c;
    builder->length += 1;
}

void str_builder_append_utf8(StrBuilder *builder, uint32_t code_point) {
    if (code_point < 0x80) {
        str_builder_append_char(builder, (char)code_point);
    } else if (code_point < 0x800) {
        str_builder_append_char(builder, (char)(0xC0 | (code_point >> 6)));
        str_builder_append_char(builder, (char)(0x80 | (code_point & 0x3F)));
    } else if (code_point < 0x10000) {
        str_builder_append_char(builder, (char)(0xE0 | (code_point >> 12)));
        str_builder_append_char(builder, (char)(0x80 | ((code_point >> 6) & 0x3F)));
        str_builder_append_char(builder, (char)(0x80 | (code_point & 0x3F)));
    } else {
        str_builder_append_char(builder, (char)(0xF0 | (code_point >> 18)));
        str_builder_append_char(builder, (char)(0x80 | ((code_point >> 12) & 0x3F)));
        str_builder_append_char(builder, (char)(0x80 | ((code_point >> 6) & 0x3F)));
        str_builder_append_char(builder, (char)(0x80 | (code_point & 0x3F)));
    }
}

/* The first vsnprintf only measures; the second writes, now that the room is reserved. The
   +1 is for the '\0' vsnprintf always writes, which the next append overwrites. */
static void append_format(StrBuilder *builder, const char *format, va_list arguments) {
    va_list arguments_again;
    va_copy(arguments_again, arguments);
    int length = vsnprintf(nullptr, 0, format, arguments);
    assert(length >= 0);
    reserve(builder, (size_t)length + 1);
    vsnprintf(builder->data + builder->length, (size_t)length + 1, format, arguments_again);
    builder->length += (size_t)length;
    va_end(arguments_again);
}

void str_builder_append_format(StrBuilder *builder, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    append_format(builder, format, arguments);
    va_end(arguments);
}

Str str_builder_result(const StrBuilder *builder) {
    return (Str){ builder->data, builder->length };
}

Str str_format(Arena *arena, const char *format, ...) {
    StrBuilder builder;
    str_builder_init(&builder, arena);
    va_list arguments;
    va_start(arguments, format);
    append_format(&builder, format, arguments);
    va_end(arguments);
    return str_builder_result(&builder);
}
