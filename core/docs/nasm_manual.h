/*
 * docs/nasm_manual.h — the NASM manual (nasm-<version>-xdoc.zip) as documentation pages.
 *
 * One page per chapter and appendix (its introduction and the list of its sections) and one
 * per section (h3); in appendix F, the instruction list, each subsection (h4) is a page too.
 * The manual's own index (nasmix.html) becomes exact search terms pointing at the right
 * anchor. This is asmdbg/docs/nasm.py; its pages are the reference the tests compare with.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

/* The pages (DocsSourcePage *) of the archive at `path`, in `arena`; the root page "nasm",
   titled with `version`, comes last. Fails when the archive cannot be read. */
[[nodiscard]] bool docs_nasm_manual_import(Arena *arena, Str path, Str version, Vec *pages,
                                           Error *error);
