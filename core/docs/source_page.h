/*
 * docs/source_page.h — a page of documentation as the importers build it.
 *
 * Every source (the NASM manual, cppreference, the SDL wiki...) is converted into the same
 * model, which the viewer of the UI paints and the index searches (asmdbg/docs/model.py in
 * the Python version). A page is a list of blocks: headings, paragraphs, code, lists and
 * tables. Text inside them is a list of spans, each with one format (plain, code, italic,
 * bold) and optionally a link: either another page ("nasm/5.6", "c/memory/malloc#Example")
 * or a web address. The page also carries what the index needs and the viewer does not see:
 * its exact search terms (keywords) and the titles of its anchors.
 *
 * The JSON of a page (docs_source_page_json) is the one the viewer receives, member for member
 * as Python wrote it.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/map.h"
#include "base/str.h"
#include "base/value.h"
#include "base/vec.h"

typedef enum : uint8_t {
    DOCS_FORMAT_PLAIN,
    DOCS_FORMAT_CODE,
    DOCS_FORMAT_ITALIC,
    DOCS_FORMAT_BOLD,
} DocsFormat;

typedef struct {
    Str text;
    DocsFormat format;
    Str link;                   /* empty: no link */
} DocsSpan;

/* A line break forced inside a paragraph (<br>): the character U+2028 while the spans are
   built; docs_spans_normalize turns it into "\n". */
extern const Str DOCS_LINE_BREAK;

typedef enum : uint8_t {
    DOCS_BLOCK_HEADING,
    DOCS_BLOCK_PARAGRAPH,
    DOCS_BLOCK_CODE,
    DOCS_BLOCK_LIST,
    DOCS_BLOCK_TABLE,
    DOCS_BLOCK_EXAMPLE,         /* how to call a function, in C and in NASM (D3) */
} DocsBlockKind;

typedef struct {
    Str language;               /* "c" or "nasm" */
    Str text;
} DocsExampleVariant;

typedef struct {
    DocsBlockKind kind;
    int level;                  /* heading: 1 the page title, 2 and 3 inside it */
    Str id;                     /* heading: its anchor, may be empty */
    Vec spans;                  /* heading, paragraph: DocsSpan */
    Str language;               /* code: "nasm", "c", "shell", "text" */
    Str text;                   /* code */
    bool is_ordered;            /* list */
    Vec items;                  /* list: Vec * per item, each a list of DocsBlock * */
    bool has_labels;            /* list: each item has a label ("1)", "5-8)"), maybe empty */
    Vec labels;                 /* list: Str per item */
    bool is_numbered;           /* list made of cppreference's numbered items; not written */
    bool has_header;            /* table: the first row is a header */
    Vec rows;                   /* table: Vec per row, of Vec per cell, of DocsSpan */
    Vec variants;               /* example: DocsExampleVariant, the C one first */
    bool is_official;           /* example: the page's own code, not built from the prototype */
    bool is_official_first;     /* example: "official" written before "variants" (Win32 pages) */
    Str missing;                /* example: why there is no NASM variant; empty when there is */
    Vec notes;                  /* example: notes on the NASM variant, a Vec of DocsSpan each */
} DocsBlock;

typedef struct {
    Str id;                     /* "nasm/5.6", "c/memory/malloc" */
    Str library;                /* "nasm", "c" */
    Str title;
    Str kind;                   /* index, chapter, section, function, header... */
    Str signature;              /* functions: the first declaration */
    Str parent;                 /* the page above it, empty for a root */
    Vec blocks;                 /* DocsBlock * */
    /* Search terms, each "PREFIX TERM #ANCHOR" without the spaces: the prefix '!' marks a term
       the page defines, '@' one from an index of the source, '~' free text for the full-text
       search only; the anchor is optional (docs_split_keyword). */
    Vec keywords;               /* Str */
    Map anchors;                /* anchor -> Str * title of its heading, for search results */
} DocsSourcePage;

/* A new empty page in `arena`; the strings are not copied. */
DocsSourcePage *docs_source_page_new(Arena *arena, Str id, Str library, Str title, Str kind);

/* Remembers the heading title of `anchor`, replacing an earlier one. */
void docs_source_page_set_anchor(DocsSourcePage *page, Arena *arena, Str anchor, Str title);

/* A new block of `kind` with its lists ready. */
DocsBlock *docs_block_new(Arena *arena, DocsBlockKind kind);

/* "@!term#anchor" -> "@!", "term", "anchor". A '#' at the start of the term belongs to it
   ("!#include" is the term "#include"); the anchor starts at the next '#'. */
void docs_split_keyword(Str keyword, Str *prefix, Str *term, Str *anchor);

/* Spans as the viewer gets them: runs of white space made one space (code spans too: <pre>
   text never becomes spans), neighbours with the same format and link joined, the text
   trimmed at both ends, line breaks made "\n" without the spaces around them, and empty spans
   dropped. A new Vec of DocsSpan in `arena`. */
Vec docs_spans_normalize(Arena *arena, const Vec *spans);

/* The text of the spans joined. */
Str docs_spans_text(Arena *arena, const Vec *spans);

/* The plain text of blocks, one line per paragraph, heading, list item or table row: what
   the full-text search indexes as the page's body. Of an example only the C variant counts:
   the NASM one is generated. */
Str docs_blocks_text(Arena *arena, const Vec *blocks);

/* The page as the viewer receives it: id, library, title, kind, signature, parent, blocks. */
Value *docs_source_page_json(Arena *arena, const DocsSourcePage *page);

/* Blocks as JSON (the "blocks" member of a page). */
Value *docs_blocks_json(Arena *arena, const Vec *blocks);
