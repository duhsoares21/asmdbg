/*
 * analysis/c_lexer.h — the tokens of a C file, for the readers that only need names and
 * punctuation (go to definition in C, the C side of the crash explanation; phase C10c).
 *
 * Comments are skipped, strings and character constants are single tokens, and every token
 * knows its line and the byte where it starts on that line. Tokens of a preprocessor line
 * (`#define X 1`, continued with a backslash) are marked, so a reader can treat them apart;
 * the file name of `#include <stdio.h>` is one string token. Punctuators are single
 * characters, except `->`, `...` and `##`, which the readers need whole.
 *
 * This is not a preprocessor: macros are not expanded and `#if` is not evaluated.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    CTOKEN_NAME,                /* identifiers and keywords */
    CTOKEN_NUMBER,
    CTOKEN_STRING,              /* "...", and <...> after #include */
    CTOKEN_CHAR,                /* '...' */
    CTOKEN_PUNCT,
} CTokenKind;

typedef struct {
    CTokenKind kind;
    bool is_directive;          /* part of a preprocessor line, the '#' included */
    Str text;                   /* a view of the source */
    int line;                   /* 1-based */
    int column;                 /* bytes from the start of the line */
} CToken;

/* The tokens of `text` (CToken), in `arena`. The views point into `text`. */
Vec c_lex(Arena *arena, Str text);

/* Whether the token is the punctuator `punct` ("->", "{", ...) or the name `name`. */
bool c_token_is(const CToken *token, const char *punct);
