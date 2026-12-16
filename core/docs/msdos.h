/*
 * docs/msdos.h — the MS-DOS 2.0 technical documents as documentation pages.
 *
 * Microsoft published the MS-DOS 2.0 sources under the MIT license (github.com/microsoft/
 * MS-DOS); the source is a list of their files, each pinned by its SHA-256. SYSCALL.DOC
 * becomes one page per system call, with the INT 21h function number taken from the EQUs of
 * DOSSYM.ASM in the same release, plus a chapter listing them; each other .DOC becomes one
 * page; an index page links them. The text stays as it is: code page 437 decoded, one
 * preformatted block per page of the original document (pages are separated by form feeds).
 * This is convert_msdos of asmdbg/docs/dosdocs.py; its pages are the reference the tests
 * compare with.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

/* The pages (DocsSourcePage *) of the files in the folder `path`, in `arena`. `version` is not
   used, as in Python. Fails when a file cannot be read. */
[[nodiscard]] bool docs_msdos_import(Arena *arena, Str path, Str version, Vec *pages,
                                     Error *error);
