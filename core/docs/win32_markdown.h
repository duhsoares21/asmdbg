/*
 * docs/win32_markdown.h — the Markdown of Microsoft Learn's Win32 pages, turned into HTML.
 *
 * The Win32 reference (the MicrosoftDocs sdk-api and win32 repositories) is Markdown with HTML
 * mixed in: tables, definition lists and bold text are often written as tags. Instead of a
 * second Markdown reader, a page becomes HTML, the Markdown parts translated and the tags
 * passed through, and the HTML is then read by the same converter as cppreference
 * (docs/mediawiki). The translation covers what these pages use: the YAML front matter
 * (dropped), code fences, headings (with Learn's "-param NAME" and "-field NAME" sections),
 * pipe tables, quotes and alerts ("> [!NOTE]"), lists and paragraphs; inside a line, code,
 * links, bold, italic and backslash escapes. This is md_to_html of asmdbg/docs/win32docs.py,
 * whose output it repeats byte for byte.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"

/* The HTML of a whole page, in `arena`. */
Str docs_win32_markdown_html(Arena *arena, Str markdown);

/* One line of inline Markdown as HTML; tags already in the line pass unchanged. */
Str docs_win32_markdown_inline(Arena *arena, Str text);

/* `text` with &, <, >, " and ' written as character references (Python's html.escape). */
Str docs_win32_markdown_escape(Arena *arena, Str text);
