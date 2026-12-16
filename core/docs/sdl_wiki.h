/*
 * docs/sdl_wiki.h — the SDL wiki (SDL3, SDL3_ttf, SDL3_image, SDL3_mixer) as documentation
 * pages.
 *
 * The source is the wiki's own repository (libsdl-org/sdlwiki) at a pinned commit: one
 * Markdown file per page, in a folder per library. Each file becomes a page (docs/markdown.h);
 * its category footer gives the page's kind (function, struct, enum...). A function page also
 * gets a call example with two variants: C (the page's official example when it has one,
 * otherwise the call built from the prototype) and NASM (the minimal System V call,
 * docs/call_example.h), with the types it needs read from the Syntax blocks of the type pages.
 * This is asmdbg/docs/sdlwiki.py; its pages are the reference the tests compare with.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"
#include "docs/c_types.h"

/* One Markdown file of the wiki, with what its footer and Syntax block say. */
typedef struct {
    Str folder;                 /* "SDL3", "SDL3_ttf", "SDL3_image", "SDL3_mixer" */
    Str name;                   /* the page name: "SDL_CreateWindow" */
    Str text;
    Str kind;                   /* function, struct, enum, datatype, macro, ... or page */
    Vec categories;             /* Str: "CategoryAPI", "CategoryAPIFunction"... */
    bool has_syntax;
    Str syntax;                 /* the C code of the "## Syntax" block */
} DocsSdlWikiFile;

/* The wiki's files (DocsSdlWikiFile) in the archive at `path`, in archive order, in
   `arena`. Fails when the archive cannot be read. */
[[nodiscard]] bool docs_sdl_wiki_read(Arena *arena, Str path, Vec *files, Error *error);

/* The types the prototypes use: SDL's scalars and the Syntax blocks of every page that is
   not a function, read in archive order (the order matters, docs/c_types.h). */
void docs_sdl_wiki_types(DocsTypes *types, Arena *arena, const Vec *files);

/* The pages (DocsSourcePage *) of the archive at `path`, in `arena`, sorted by folder and
   name. `version` is not used, as in Python. Fails when the archive cannot be read. */
[[nodiscard]] bool docs_sdl_wiki_import(Arena *arena, Str path, Str version, Vec *pages,
                                        Error *error);
