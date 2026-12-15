/*
 * base/file.h — reading and writing whole files.
 *
 * The core reads sources, listings and configuration in one go and works on the text in
 * memory; nothing it handles is large enough to need streaming. Paths are UTF-8, so names
 * with accents or other non-ASCII characters work.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

/* Reads the whole file into memory taken from `arena`; the text lives as long as the arena.
   The bytes are returned as they are, with no newline or encoding conversion. */
[[nodiscard]] bool file_read_all(Arena *arena, Str path, Str *text, Error *error);

/* Creates the file, or replaces its contents, with exactly the bytes of `text`. */
[[nodiscard]] bool file_write_all(Str path, Str text, Error *error);

/* Whether `path` names an existing file (not a directory). */
bool file_exists(Str path);
