/*
 * analysis/c_lexer.c — the tokens of a C file. See c_lexer.h.
 */
#include "analysis/c_lexer.h"

#include <string.h>

typedef struct {
    Str text;
    size_t at;
    int line;
    size_t line_start;
    bool in_directive;
    bool at_line_start;         /* only white space since the line began */
    Vec *tokens;
} Lexer;

static bool is_name_start(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'
           || (unsigned char)c >= 0x80;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_name_char(char c) {
    return is_name_start(c) || is_digit(c);
}

static char peek(const Lexer *lexer, size_t ahead) {
    size_t at = lexer->at + ahead;
    return at < lexer->text.length ? lexer->text.data[at] : '\0';
}

/* Moves past one character, counting lines. A newline ends a preprocessor line unless a
   backslash continued it. */
static void advance(Lexer *lexer) {
    char c = lexer->text.data[lexer->at];
    lexer->at += 1;
    if (c != '\n') {
        return;
    }
    bool continued = false;
    for (size_t back = lexer->at - 1; back > lexer->line_start; back--) {
        char before = lexer->text.data[back - 1];
        if (before == '\r') {
            continue;
        }
        continued = before == '\\';
        break;
    }
    lexer->in_directive = lexer->in_directive && continued;
    lexer->line += 1;
    lexer->line_start = lexer->at;
    lexer->at_line_start = true;
}

static void add(Lexer *lexer, CTokenKind kind, size_t start, int line, size_t line_start) {
    *(CToken *)vec_push(lexer->tokens) = (CToken){
        .kind = kind, .is_directive = lexer->in_directive,
        .text = str_slice(lexer->text, start, lexer->at), .line = line,
        .column = (int)(start - line_start) };
    lexer->at_line_start = false;
}

/* A string or character constant up to its closing quote (or the end of the line). */
static void skip_quoted(Lexer *lexer, char quote) {
    advance(lexer);
    while (lexer->at < lexer->text.length) {
        char c = peek(lexer, 0);
        if (c == '\\' && lexer->at + 1 < lexer->text.length) {
            advance(lexer);
            advance(lexer);
        } else if (c == quote) {
            advance(lexer);
            return;
        } else if (c == '\n') {
            return;
        } else {
            advance(lexer);
        }
    }
}

static bool skip_comment(Lexer *lexer) {
    if (peek(lexer, 0) != '/') {
        return false;
    }
    if (peek(lexer, 1) == '/') {
        while (lexer->at < lexer->text.length && peek(lexer, 0) != '\n') {
            advance(lexer);
        }
        return true;
    }
    if (peek(lexer, 1) != '*') {
        return false;
    }
    bool at_line_start = lexer->at_line_start;
    advance(lexer);
    advance(lexer);
    while (lexer->at < lexer->text.length && !(peek(lexer, 0) == '*' && peek(lexer, 1) == '/')) {
        advance(lexer);
    }
    if (lexer->at < lexer->text.length) {
        advance(lexer);
        advance(lexer);
    }
    lexer->at_line_start = lexer->at_line_start || at_line_start;
    return true;
}

/* The last two tokens are '#' and "include" (or "embed") on a directive line. */
static bool after_include(const Lexer *lexer) {
    size_t count = lexer->tokens->count;
    if (!lexer->in_directive || count < 2) {
        return false;
    }
    const CToken *hash = vec_at(lexer->tokens, count - 2);
    const CToken *name = vec_at(lexer->tokens, count - 1);
    return c_token_is(hash, "#")
           && (c_token_is(name, "include") || c_token_is(name, "embed")
               || c_token_is(name, "include_next"));
}

static void lex_one(Lexer *lexer) {
    char c = peek(lexer, 0);
    size_t start = lexer->at;
    int line = lexer->line;
    size_t line_start = lexer->line_start;
    if (c == '#' && lexer->at_line_start) {
        lexer->in_directive = true;
    }
    if (is_name_start(c)) {
        while (lexer->at < lexer->text.length && is_name_char(peek(lexer, 0))) {
            advance(lexer);
        }
        /* L"...", u8"...": the prefix belongs to the string */
        char next = peek(lexer, 0);
        size_t length = lexer->at - start;
        if ((next == '"' || next == '\'') && length <= 2) {
            skip_quoted(lexer, next);
            add(lexer, next == '"' ? CTOKEN_STRING : CTOKEN_CHAR, start, line, line_start);
            return;
        }
        add(lexer, CTOKEN_NAME, start, line, line_start);
    } else if (is_digit(c) || (c == '.' && is_digit(peek(lexer, 1)))) {
        /* pp-number: digits, letters, '.', '\'' and a sign after an exponent */
        while (lexer->at < lexer->text.length) {
            char d = peek(lexer, 0);
            if ((d == '+' || d == '-') && lexer->at > start) {
                char before = (char)(lexer->text.data[lexer->at - 1] | 0x20);
                if (before != 'e' && before != 'p') {
                    break;
                }
            } else if (!is_name_char(d) && d != '.' && d != '\'') {
                break;
            }
            advance(lexer);
        }
        add(lexer, CTOKEN_NUMBER, start, line, line_start);
    } else if (c == '"' || c == '\'') {
        skip_quoted(lexer, c);
        add(lexer, c == '"' ? CTOKEN_STRING : CTOKEN_CHAR, start, line, line_start);
    } else if (c == '<' && after_include(lexer)) {
        while (lexer->at < lexer->text.length && peek(lexer, 0) != '>' && peek(lexer, 0) != '\n') {
            advance(lexer);
        }
        if (peek(lexer, 0) == '>') {
            advance(lexer);
        }
        add(lexer, CTOKEN_STRING, start, line, line_start);
    } else {
        size_t length = (c == '-' && peek(lexer, 1) == '>')   ? 2
                        : (c == '#' && peek(lexer, 1) == '#') ? 2
                        : (c == '.' && peek(lexer, 1) == '.' && peek(lexer, 2) == '.') ? 3
                                                                                       : 1;
        for (size_t i = 0; i < length; i++) {
            advance(lexer);
        }
        add(lexer, CTOKEN_PUNCT, start, line, line_start);
    }
}

Vec c_lex(Arena *arena, Str text) {
    Vec tokens;
    vec_init(&tokens, arena, sizeof(CToken));
    Lexer lexer = { .text = text, .line = 1, .at_line_start = true, .tokens = &tokens };
    while (lexer.at < text.length) {
        char c = peek(&lexer, 0);
        if (c == '\\' && (peek(&lexer, 1) == '\n'
                          || (peek(&lexer, 1) == '\r' && peek(&lexer, 2) == '\n'))) {
            advance(&lexer);            /* a continued line: the newline does not end it */
            continue;
        }
        if (str_is_space(c)) {
            bool at_line_start = lexer.at_line_start;
            advance(&lexer);
            lexer.at_line_start = lexer.at_line_start || at_line_start;
            continue;
        }
        if (!skip_comment(&lexer)) {
            lex_one(&lexer);
        }
    }
    return tokens;
}

bool c_token_is(const CToken *token, const char *punct) {
    size_t length = strlen(punct);
    return token->text.length == length && memcmp(token->text.data, punct, length) == 0
           && token->kind != CTOKEN_STRING && token->kind != CTOKEN_CHAR;
}
