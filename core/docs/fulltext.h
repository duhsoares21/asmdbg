/*
 * docs/fulltext.h — full-text search over the pages of the documentation.
 *
 * Each page is a row with three searched columns: its title, its keywords and its body text.
 * The Python version kept them in an SQLite FTS5 table and asked
 *
 *     WHERE fts MATCH '"word" "word"*' ORDER BY bm25(fts, 10.0, 8.0, 1.0)
 *     snippet(fts, 3, '\u0002', '\u0003', '\u2026', 12)
 *
 * This module answers the same question the same way, so the C server returns the pages in
 * the order the Python one did. What FTS5 does, and is done here:
 *
 * - the query: the words of the text typed (runs of \w), each one a phrase (its unicode61
 *   words in a row); a page must contain every phrase; the last word of the last phrase also
 *   matches longer words that start with it;
 * - the rank: bm25 (SQLite's ext/fts5/fts5_aux.c, fts5Bm25Function), with the weights
 *   given per column in the table's order. That table's first column was the page id, not
 *   searched, so the 10.0 went to it: title counts 8.0, keywords 1.0 and the body 1.0;
 * - the snippet: the body window of 12 words with the most phrases in it, with the phrase
 *   marked (fts5SnippetFunction, ported step by step).
 *
 * The index is built in memory when the documentation is loaded; nothing of it is saved.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/vec.h"
#include "docs/unicode61.h"

/* The searched columns of a row, in the order of the FTS5 table. */
typedef enum : uint8_t {
    DOCS_COLUMN_TITLE,
    DOCS_COLUMN_KEYWORDS,
    DOCS_COLUMN_BODY,
} DocsColumn;

constexpr size_t DOCS_COLUMN_COUNT = 3;

/* One occurrence of a word: in which row and column, and its place among the words there. */
typedef struct {
    uint32_t row;
    uint32_t position;
    DocsColumn column;
} DocsPosting;

typedef struct {
    Str word;                   /* folded */
    size_t first;               /* its postings: postings[first .. first + count) */
    size_t count;
} DocsWord;

typedef struct {
    DocsWordRules rules;
    size_t row_count;
    uint32_t *column_sizes;     /* words in each column: [row * DOCS_COLUMN_COUNT + column] */
    uint64_t total_size;        /* words in every column of every row */
    Map words;                  /* folded word -> DocsWord */
    DocsWord **sorted_words;    /* by their bytes, for the prefix search */
    size_t word_count;
    DocsPosting *postings;      /* grouped by word; each group by row, column, position */
} DocsFulltext;

/* Builds the index of `row_count` rows in `arena`; `columns` holds DOCS_COLUMN_COUNT texts per
   row, row after row. The texts are only read while building. */
void docs_fulltext_build(DocsFulltext *fulltext, Arena *arena, const Str *columns,
                         size_t row_count);

typedef struct {
    uint32_t row;
    double score;               /* bm25, as FTS5 returns it: lower is better */
} DocsHit;

/* What a query matched: its phrases (each one with every place it occurs) and the rows
   that contain all of them, best first (equal scores: row order). */
typedef struct {
    Vec phrases;                /* DocsPhrase, opaque outside fulltext.c */
    Vec hits;                   /* DocsHit */
} DocsMatch;

/* Runs the free-text `query` (as typed in the search box). A query with no words matches
   nothing. Everything goes in `arena`. */
void docs_fulltext_match(const DocsFulltext *fulltext, Arena *arena, Str query,
                         DocsMatch *match);

/* The snippet of `row` for the match: about 12 words of `body` (the row's body text) around
   the best place, the phrases between \u0002 and \u0003, "…" where text was cut. */
Str docs_fulltext_snippet(const DocsFulltext *fulltext, Arena *arena, const DocsMatch *match,
                          uint32_t row, Str body);
