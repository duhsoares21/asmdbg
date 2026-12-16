/*
 * docs/index.h — the installed documentation: its pages and the search over them.
 *
 * The documentation is built once (`asmdbg docs build`) into docs.index, next to the
 * downloads, and read whole into memory by the server, so a build running beside it can
 * replace the file. The file holds the tables the Python version kept in docs.sqlite
 * (asmdbg/docs/index.py) in a simple layout:
 *
 *     asmdbg docs index 1\n
 *     META
 *     for each page, in the index's order:
 *         ID LIBRARY TITLE KIND SIGNATURE PARENT KEYWORDS BODY JSON TERM_COUNT
 *         TERM ANCHOR WEIGHT          (TERM_COUNT times)
 *
 * where every field is its length in bytes, ':', the bytes (UTF-8) and '\n'. META is a JSON
 * object (the sources installed and the format), JSON is the page as the viewer receives it,
 * KEYWORDS and BODY are the text the full-text search reads, and the terms are the exact
 * names (instructions, functions, directives) with their weights, which rank first.
 *
 * Search, as index.py's DocsIndex.search: exact terms equal to the query, then terms that
 * start with it, then full-text results (docs/fulltext); each page and anchor once. Terms are
 * ASCII and lower case, and the query is lowered in ASCII only, as SQLite's LIKE does.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/map.h"
#include "base/str.h"
#include "base/value.h"
#include "base/vec.h"
#include "docs/fulltext.h"

typedef struct {
    Str id;                     /* "nasm/5.6", "sdl3/SDL_Init" */
    Str library;
    Str title;
    Str kind;                   /* section, function, macro, struct... */
    Str signature;
    Str parent;
    Str keywords;
    Str body;
    Str json;
} DocsPage;

typedef struct {
    Str term;
    Str anchor;
    double weight;
    uint32_t page;
} DocsTerm;

typedef struct {
    Value *meta;
    Vec pages;                  /* DocsPage, in the index's order */
    Vec terms;                  /* DocsTerm, in the file's order */
    Map pages_by_id;            /* id -> DocsPage */
    DocsFulltext fulltext;      /* row = the page's place in `pages` */
} DocsIndex;

/* Reads the index at `path` into `arena`; everything in it lives as long as the arena. */
[[nodiscard]] bool docs_index_load(DocsIndex *index, Arena *arena, Str path, Error *error);

typedef struct {
    Str id;
    Str anchor;                 /* empty: the page itself */
    Str title;
    Str section;                /* the anchor's heading */
    Str library;
    Str kind;
    Str snippet;                /* full-text results only */
} DocsResult;

/* At most `limit` results for `query`, best first. `library` filters by library: a list
   separated by commas, an item ending in '*' is a prefix ("c,sdl3*"); empty: all. */
Vec docs_index_search(const DocsIndex *index, Arena *arena, Str query, size_t limit,
                      Str library);                                  /* DocsResult */

/* The best page for a word of the editor (F1): exact terms only. False when none. Only
   id, anchor and title are set. */
bool docs_index_lookup(const DocsIndex *index, Arena *arena, Str word, Str library,
                       DocsResult *hit);

/* The page called `id`, or nullptr. */
const DocsPage *docs_index_page(const DocsIndex *index, Str id);

typedef struct {
    Str library;
    size_t pages;
} DocsLibrary;

/* Every library with its number of pages, by name. */
Vec docs_index_libraries(const DocsIndex *index, Arena *arena);     /* DocsLibrary */
