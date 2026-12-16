/*
 * docs/build.h — building the offline documentation: every source fetched, converted and
 * written into one index.
 *
 * `asmdbg-core docs build` (and the UI's install button) downloads the pinned sources that
 * are missing (docs/fetch.h), runs each one's importer (the NASM manual, cppreference, the
 * SDL wiki, Win32, MS-DOS and the interrupt list), adds the two pages of the "about" library
 * (the home page that links every library, and the licenses and attribution of each source)
 * and writes docs.index (format in docs/index.h) in the documentation folder. The file is
 * written beside and renamed over the old one, so a server reading the old index never sees
 * half a file. This is asmdbg/docs/build.py with the docs.index half of index.py; the file is
 * the same, byte for byte, as the one the Python version writes.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"
#include "docs/fetch.h"
#include "docs/sources.h"

/* The pages of one source (DocsSourcePage *) from its archive or folder at `path`. */
typedef bool DocsImporter(Arena *arena, Str path, Str version, Vec *pages, Error *error);

/* The importer of the source called `key`; nullptr when there is none. */
DocsImporter *docs_build_importer(Str key);

/* The home page ("about/index") and the licenses page ("about/licenses") for the sources
   built (const DocsSource *, in order). */
void docs_build_about_pages(Arena *arena, const Vec *sources, Vec *pages);

/* Writes `pages` (DocsSourcePage *) as docs.index at `path`, with the meta object of the
   sources built: their version, SHA-256 and license. */
[[nodiscard]] bool docs_build_write_index(Arena *arena, Str path, const Vec *pages,
                                          const Vec *sources, Error *error);

/* Builds the documentation of `sources` (const DocsSource *, in order) into `folder` (its
   downloads in `folder`\downloads): fetches, converts, writes docs.index. With `offline`
   nothing is downloaded. The progress lines are the Python version's, in Portuguese. The
   index path and its number of pages go to `index_path` and `page_count`. */
[[nodiscard]] bool docs_build(Arena *arena, Str folder, const Vec *sources, bool offline,
                              DocsProgress *progress, void *context, Str *index_path,
                              size_t *page_count, Error *error);
