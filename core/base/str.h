/*
 * base/str.h — text as a pointer and a length.
 *
 * Str is how the core passes text around: a view of bytes it does not own, with no '\0'
 * needed at the end. That makes cutting text cheap (a slice is just another view) and lets a
 * line of a source file be handled without copying it. Text is UTF-8. Conversion to a
 * '\0'-terminated string happens only at the edge, for the C library and the Windows API.
 *
 * StrBuilder assembles new text piece by piece in an arena (JSON answers, command lines).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"

typedef struct {
    const char *data;
    size_t length;
} Str;

/* A Str for a string literal, with the length known at compile time: STR_LIT("rsp"). */
#define STR_LIT(literal) ((Str){ (literal), sizeof(literal) - 1 })

/* The two arguments printf needs for "%.*s": printf("%.*s", STR_PRINT(name)). */
#define STR_PRINT(text) (int)(text).length, (text).data

/* A view of a '\0'-terminated string (not copied). */
Str str_from_cstr(const char *cstr);

bool str_equal(Str a, Str b);
bool str_starts_with(Str text, Str prefix);
bool str_ends_with(Str text, Str suffix);

/* The bytes from `begin` up to, not including, `end`. Both must be within the text. */
Str str_slice(Str text, size_t begin, size_t end);

/* Finds the first occurrence of `needle`; on success stores its position in `index`. */
bool str_find(Str text, Str needle, size_t *index);

/* The text without spaces, tabs, carriage returns and line feeds at either end. */
Str str_trim(Str text);

/* Python's white space for str.split() and \s, in ASCII: ' ', '\t' to '\r' and the
   separators 0x1c to 0x1f. */
bool str_is_space(char c);

/* A character of \w: a letter, a digit, '_' or any byte from 0x80 up. Those bytes are part
   of a UTF-8 character, and Python counts accented letters as word characters. */
bool str_is_word_char(char c);

/* Whether `at` is a word boundary of `text` (\b): a word character on one side only. */
bool str_is_word_boundary(Str text, size_t at);

/* Copies in `arena` with the ASCII letters changed; other bytes stay. */
Str str_lower(Arena *arena, Str text);
Str str_upper(Arena *arena, Str text);

/* A copy of the bytes in `arena`, so the result outlives the original. */
Str str_copy(Arena *arena, Str text);

/* A '\0'-terminated copy in `arena`, for functions that need one. */
char *str_to_cstr(Arena *arena, Str text);

/* New text in `arena`, printf style. */
[[gnu::format(gnu_printf, 2, 3)]]
Str str_format(Arena *arena, const char *format, ...);

typedef struct {
    Arena *arena;
    char *data;
    size_t length;
    size_t capacity;
} StrBuilder;

void str_builder_init(StrBuilder *builder, Arena *arena);
void str_builder_append(StrBuilder *builder, Str text);
void str_builder_append_char(StrBuilder *builder, char c);

/* Appends the UTF-8 bytes of one Unicode code point (escapes in JSON and TOML strings). */
void str_builder_append_utf8(StrBuilder *builder, uint32_t code_point);

[[gnu::format(gnu_printf, 2, 3)]]
void str_builder_append_format(StrBuilder *builder, const char *format, ...);

/* The text built so far. It lives in the builder's arena; appending more may move it, so
   take the result when the text is complete. */
Str str_builder_result(const StrBuilder *builder);
