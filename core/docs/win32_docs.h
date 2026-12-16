/*
 * docs/win32_docs.h — the basic Win32 reference (windows and buttons) as documentation pages.
 *
 * The source is a list of Markdown files of Microsoft Learn, each pinned by its SHA-256
 * (docs/sources.h): API pages of the MicrosoftDocs sdk-api repository and message pages of
 * the win32 repository. A file becomes HTML (docs/win32_markdown.h), then blocks
 * (docs/mediawiki.h); its name comes from the front matter, its links point to the other
 * pages of the list or back to Learn, and the pages of functions, structures, callbacks and
 * messages get their Syntax and their C/NASM example from the declarations in
 * docs/win32_api.h. An index page lists them all. This is asmdbg/docs/win32docs.py; its pages
 * are the reference the tests compare with.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

/* The pages (DocsSourcePage *) of the files in the folder `path`, in `arena`: one per file,
   sorted by repository and path, then the index. `version` is not used, as in Python. Fails
   when a file cannot be read. */
[[nodiscard]] bool docs_win32_import(Arena *arena, Str path, Str version, Vec *pages,
                                     Error *error);
