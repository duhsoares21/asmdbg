/*
 * nasm/text.h — the lexical rules of NASM source text.
 *
 * Several readers look at the same lines in different ways: the directive scan reads the
 * original source, the parser reads the output of `nasm -E`, and the expression reader reads
 * operands. They agree on the small rules collected here: where a comment starts, where a
 * string ends and what bytes it holds, how lines split and join, and which characters make
 * up a name.
 *
 * During the migration the messages built here must read exactly like the Python version's,
 * so nasm_quote reproduces the way Python shows a piece of text in an error.
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

/* The line without its ';' comment. A ';' inside '...', "..." or `...` is not a comment. */
Str nasm_strip_comment(Str line);

/* Whether `c` can continue a name (letters, digits, _ . ? $ @ # ~ and any non-ASCII byte). */
bool nasm_is_name_char(char c);

/* Whether `c` can start a label or symbol name: an ASCII letter, _ . or @. */
bool nasm_is_name_start(char c);

/* The position right after the string that starts at text[start] (a quote). Inside `...`
   a backslash protects the next character. Fails when the string never ends. */
[[nodiscard]] bool nasm_string_end(Str text, size_t start, size_t *end, Error *error);

/* The bytes of a string token, quotes included in `token`: '...' and "..." are taken as
   they are; `...` understands the C-style escapes NASM documents (\n, \x41, \101, €). */
Str nasm_string_decode(Arena *arena, Str token);

/* Lines as Python's str.splitlines() cuts them: at \n, \r\n, \r, \v, \f and \x1c-\x1e.
   Starts at *at and moves it past the line ending; false at the end of the text. */
bool nasm_next_line(Str text, size_t *at, Str *line);

/* A logical line of a source file: lines ending in '\' are joined to the next one (with a
   space) after their comments are removed. */
typedef struct {
    int first_line;         /* where it starts, from 1 */
    Str code;               /* without comments; lives in the arena when lines were joined */
} NasmLogicalLine;

typedef struct {
    Str text;
    size_t at;
    int line_number;        /* of the last line read */
} NasmLineReader;

void nasm_line_reader_init(NasmLineReader *reader, Str text);
bool nasm_next_logical_line(Arena *arena, NasmLineReader *reader, NasmLogicalLine *line);

/* Whitespace as Python's str.strip() and split() see it in ASCII text. */
bool nasm_is_space(char c);
Str nasm_trim(Str text);
Str nasm_trim_end(Str text);

/* A copy with ASCII letters in lower case. */
Str nasm_lower(Arena *arena, Str text);

/* Compares ignoring the case of ASCII letters. */
bool nasm_equal_ignoring_case(Str a, Str b);

/* `text` as error messages quote it: 'mov ax' — or "it's" when it holds a single quote and
   no double quote — with the backslash, the quote and control characters escaped. */
Str nasm_quote(Arena *arena, Str text);

/* Bytes as messages show them: b'abc', with every byte outside printable ASCII as \xNN. */
Str nasm_quote_bytes(Arena *arena, Str bytes);
