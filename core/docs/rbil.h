/*
 * docs/rbil.h — Ralf Brown's Interrupt List as documentation pages.
 *
 * The source is release 61 of the list: the four archives inter61a-d.zip, kept unmodified,
 * holding the files INTERRUP.A to INTERRUP.R (code page 437 text). Each file is a sequence of
 * entries under a header line ("--------D-214C-----..." = category D, INT 21h, AH=4Ch). Only
 * the core of the list is taken: the DOS kernel (D), the BIOS (B), CPU-generated interrupts
 * (C), the video BIOS (V on INT 10h) and the mouse driver (M on INT 33h). Each entry becomes
 * a page with its original text, its "SeeAlso" references made links when the entry they name
 * was taken too, and its references to tables of other entries listed at the end; a chapter
 * per interrupt and an index page list them. This is convert_rbil of asmdbg/docs/dosdocs.py;
 * its pages are the reference the tests compare with.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

/* The pages (DocsSourcePage *) of the archives in the folder `path`, in `arena`. `version` is
   not used, as in Python. Fails when an archive cannot be read. */
[[nodiscard]] bool docs_rbil_import(Arena *arena, Str path, Str version, Vec *pages,
                                    Error *error);
