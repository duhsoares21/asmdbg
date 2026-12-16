/*
 * docs/markdown.h — the Markdown of the SDL wiki into blocks of the page model.
 *
 * The wiki pages are Markdown files: headings, paragraphs, fenced code, lists (nested by
 * indentation), pipe tables and quotes, with code spans, links, emphasis and <br> inside the
 * text. This is the _Md class of asmdbg/docs/sdlwiki.py, rule for rule, including the way its
 * regular expressions resolve unusual input (an unclosed code span, a "]" inside a link text),
 * because the pages it produced are the reference.
 *
 * Text is UTF-8. A word character is a letter, a digit, '_' or any non-ASCII byte (as in
 * base/str), and only ASCII letters change case in anchors: the wiki has no heading where
 * that differs from Python.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"
#include "docs/source_page.h"

typedef struct {
    void *context;
    /* The target in the page model of a Markdown link; empty for none. */
    Str (*link)(void *context, Arena *arena, Str href);
} DocsMarkdownHooks;

/* The blocks (DocsBlock *) of `lines` (a Vec of Str, without line ends), in `arena`. */
Vec docs_markdown_blocks(Arena *arena, const Vec *lines, const DocsMarkdownHooks *hooks);

/* The spans of one line of inline Markdown, normalized (docs_spans_normalize). */
Vec docs_markdown_spans(Arena *arena, Str text, const DocsMarkdownHooks *hooks);

/* The cells (Str, trimmed) of a table row: "| a | `b|c` | d \| e |" has "a", "`b|c`" and
   "d | e": a '|' inside code does not split, "\|" is a '|' (sdlwiki.py's _split_row). */
Vec docs_markdown_split_row(Arena *arena, Str row);
