/*
 * docs/unicode61.h — splitting text into the words the documentation search looks for.
 *
 * The search ranks pages with the rules of SQLite's FTS5 full-text search, which the Python
 * version used (asmdbg/docs/index.py), so both find the same pages in the same order. A word
 * is what FTS5's "unicode61" tokenizer calls a token: a run of letters, digits and
 * private-use characters, folded to lower case with the accents removed ("remove_diacritics
 * 2"). A combining accent continues a word and is dropped from it, but never starts one.
 *
 * Which characters separate words and how each one folds is data, not code: unicode61.txt,
 * generated from SQLite itself by tools/gen_unicode61.py and built into the executable.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    DOCS_CHAR_SEPARATOR,
    DOCS_CHAR_WORD,
    DOCS_CHAR_ACCENT,           /* continues a word, dropped from it; never starts one */
} DocsCharKind;

typedef struct {
    Vec separators;             /* DocsCodeRange, ascending */
    Vec folds;                  /* DocsFold, ascending by code */
    bool is_ascii_word[128];
} DocsWordRules;

/* Reads the built-in table into `arena`. */
void docs_word_rules_init(DocsWordRules *rules, Arena *arena);

/* What `code` is; for word characters, `folded` gets what it becomes inside a word. */
DocsCharKind docs_word_rules_classify(const DocsWordRules *rules, uint32_t code,
                                      uint32_t *folded);

/* One word of a text: its folded form and where it was, in bytes. */
typedef struct {
    Str folded;                 /* valid until the next docs_tokenizer_next */
    size_t begin;
    size_t end;
} DocsToken;

typedef struct {
    const DocsWordRules *rules;
    Str text;
    size_t at;
    StrBuilder folded;
} DocsTokenizer;

/* Prepares to walk the words of `text`; the folded words are built in `arena`. */
void docs_tokenizer_init(DocsTokenizer *tokenizer, const DocsWordRules *rules, Arena *arena,
                         Str text);

/* The next word; false at the end of the text. */
bool docs_tokenizer_next(DocsTokenizer *tokenizer, DocsToken *token);

/* The code point that starts at `*at` in `text` (UTF-8), moving `*at` past it. */
uint32_t docs_read_utf8(Str text, size_t *at);
