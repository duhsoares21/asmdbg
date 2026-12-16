/*
 * docs/sources.h — where each part of the offline documentation comes from.
 *
 * Every source is pinned: a fixed version, URL and SHA-256, so what a user downloads is
 * exactly what the importers were written and tested against, and a changed or tampered file
 * is refused. A source is either one archive (`url` + `sha256`) or, when the repository is
 * too large to download whole, a list of single files each pinned by its own SHA-256 (then
 * `url` and `sha256` are empty and `filename` names the folder they go to). The license
 * fields feed the "Licenses and attribution" page of the documentation.
 */
#pragma once

#include <stddef.h>

#include "base/str.h"

typedef struct {
    const char *base_url;       /* the repository at a pinned commit, ending in '/' */
    const char *path;           /* appended to base_url, and the file's place under filename */
    const char *sha256;
} DocsSourceFile;

typedef struct {
    const char *key;            /* the library's id in the index: "nasm", "c", "sdl"... */
    const char *title;
    const char *version;
    const char *url;
    const char *sha256;
    const char *filename;       /* the archive's name, or the folder of a file list */
    const char *license;
    const char *license_url;
    const char *homepage;
    const char *attribution;
    const DocsSourceFile *files;
    size_t file_count;
} DocsSource;

/* Every source, in the order the documentation is built and listed. */
extern const DocsSource DOCS_SOURCES[];
extern const size_t DOCS_SOURCE_COUNT;

/* The source called `key`; nullptr when there is none. */
const DocsSource *docs_source_find(Str key);
