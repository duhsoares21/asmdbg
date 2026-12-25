/*
 * docs/fetch.h — getting the pinned files of a documentation source onto the disk.
 *
 * The documentation lives in a folder of its own (docs_fetch_folder), with the downloads in
 * `downloads/` below it. A source is downloaded only when its file is missing or its SHA-256
 * differs from the pinned one; a file is accepted only with the pinned SHA-256, and takes
 * its final name only after the check, so an interrupted download never looks complete.
 * Messages are the ones asmdbg/docs/sources.py writes, in Portuguese, because they reach
 * the user through the UI.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "docs/sources.h"

/* Receives one progress line ("baixando URL") while a source is fetched. */
typedef void DocsProgress(void *context, Str message);

/* The documentation folder: ASMDBG_DOCS_DIR when set, otherwise
   docs in asmdbg's folder (base/app_folder). */
Str docs_fetch_folder(Arena *arena);

/* Makes sure the files of `source` are in `folder` (a downloads folder), downloading what is
   missing or different, and puts in `path` the archive, or the folder of a file list. With
   `offline` nothing is downloaded: a missing or different file is a failure. `progress` may
   be nullptr. */
[[nodiscard]] bool docs_fetch(Arena *arena, const DocsSource *source, Str folder, bool offline,
                              DocsProgress *progress, void *context, Str *path, Error *error);
