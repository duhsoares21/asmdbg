/*
 * nasm/overlay.h — editor text that is not saved yet, laid over the files on disk.
 *
 * The UI analyses a source while the user types (phase E6). The text of the open editors
 * reaches the server with the request; inside that analysis every reader of a source sees
 * the editor's text instead of the file: the directive scan, the include guard check, and
 * NASM itself. NASM only reads files, so it gets a copy with the same name in a temporary
 * folder, with the original's folder added to -I (so its %include lines still find their
 * files), and the copy's path in what NASM prints is turned back into the original's.
 *
 * The overlay and its texts live in the arena of the request that brought them.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    Str path;                   /* absolute */
    Str text;
} NasmOverlayText;

typedef struct {
    Vec texts;                  /* NasmOverlayText */
} NasmOverlay;

void nasm_overlay_init(NasmOverlay *overlay, Arena *arena);

/* Lays `text` over the file at `path` (made absolute here; the text is not copied). */
void nasm_overlay_put(NasmOverlay *overlay, Str path, Str text);

/* The editor's text for `path`; false when the file has none. `overlay` may be nullptr. */
bool nasm_overlay_text(const NasmOverlay *overlay, Str path, Str *text);

/* The editor's text for `path`, or else the file read into `arena`. */
[[nodiscard]] bool nasm_overlay_read(Arena *arena, const NasmOverlay *overlay, Str path,
                                     Str *text, Error *error);

/* A source made readable for NASM: the file itself, or a copy of the editor's text. */
typedef struct {
    Str source;                 /* what to give NASM */
    Vec extra_arguments;        /* Str: the -I of the original's folder, for a copy */
    Str original;               /* the source as the project names it */
    Str folder;                 /* the copy's temporary folder; empty: no copy */
} NasmMaterialized;

/* Writes the copy when the source has editor text. Release it with
   nasm_overlay_release. */
[[nodiscard]] bool nasm_overlay_materialize(Arena *arena, const NasmOverlay *overlay,
                                            Str source, NasmMaterialized *result,
                                            Error *error);

/* `text` (NASM's output) with the copy's path, in both slash forms, changed back to the
   original's. Without a copy, `text` itself. */
Str nasm_overlay_restore_paths(Arena *arena, const NasmMaterialized *materialized, Str text);

/* Deletes the copy, if there is one. */
void nasm_overlay_release(const NasmMaterialized *materialized);
