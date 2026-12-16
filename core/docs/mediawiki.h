/*
 * docs/mediawiki.h — cppreference's MediaWiki HTML into blocks of the page model.
 *
 * cppreference pages are MediaWiki output with templates of their own: declarations
 * (t-dcl), parameters (t-par), description lists (t-dsc), revisions (t-rev), syntax lines
 * (t-sdsc) and numbered items (t-li). This module turns the content of such a page, already
 * read into a tree (docs_html_tree), into blocks (docs/source_page.h) the way cppref.py's
 * _Conv class did: block elements become blocks, everything else becomes spans of the
 * paragraph being collected, and each template has rules of its own. What the importer needs
 * besides the blocks (the declarations, for the page's signature and names, and the bold
 * words of syntax lines) is collected on the way. docs/cppreference does the rest: which
 * pages, their links, titles and search terms.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"
#include "docs/html.h"

typedef struct {
    Arena *arena;               /* what the page keeps: blocks, spans, declarations */
    Arena *scratch;             /* passing text, freed with the page's tree */
    void *context;
    /* An href in the page model (another page, a web address) built in `arena`; empty for
       none. Links marked "new" (pages not written yet) are dropped before asking. */
    Str (*link)(void *context, Arena *arena, Str href);
    Vec declarations;           /* Str: each declaration of the t-dcl tables, in order */
    Vec syntax_words;           /* Str: the bold words of t-sdsc syntax lines, trimmed */
} DocsMediawiki;

/* Prepares the conversion of one page. */
void docs_mediawiki_init(DocsMediawiki *wiki, Arena *arena, Arena *scratch, void *context,
                         Str (*link)(void *context, Arena *arena, Str href));

/* The blocks (DocsBlock *) of the page content `content`, the #mw-content-text element. */
Vec *docs_mediawiki_blocks(DocsMediawiki *wiki, const DocsHtmlNode *content);
