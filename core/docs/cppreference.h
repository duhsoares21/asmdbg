/*
 * docs/cppreference.h — the C part of cppreference (the offline "html-book" archive) as
 * documentation pages.
 *
 * Only the C language and its standard library are taken (pages under reference/en/c/,
 * without c/experimental). The MediaWiki HTML of the site is read into a tree and its
 * structures become blocks of the page model: declarations (t-dcl), parameters (t-par),
 * description lists (t-dsc), revisions (t-rev), syntax (t-sdsc), numbered items (t-li),
 * examples and references; the site's navigation is dropped. The names a page declares and
 * the names listed for it in other pages become its search terms. This is
 * asmdbg/docs/cppref.py; its pages are the reference the tests compare with.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

/* The pages (DocsSourcePage *) of the archive at `path`, in `arena`, sorted by id. `version`
   is accepted for symmetry with the other importers and not used, as in Python. Fails when
   the archive cannot be read. */
[[nodiscard]] bool docs_cppreference_import(Arena *arena, Str path, Str version, Vec *pages,
                                            Error *error);
