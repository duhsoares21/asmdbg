/*
 * docs/zip.h — reading files out of a zip archive held in memory.
 *
 * Most documentation sources arrive as zip archives (the NASM manual, the SDL wiki, Ralf
 * Brown's list). The archive is read whole into memory, its central directory is listed
 * once, and each wanted entry is decompressed on demand. Only what those archives use is
 * supported: entries stored or compressed with DEFLATE, no encryption, no zip64.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

typedef struct {
    Str name;                   /* as stored: '/' between folders, a final '/' for a folder */
    uint16_t method;            /* 0 stored, 8 DEFLATE */
    uint32_t crc32;
    uint32_t compressed_size;
    uint32_t size;
    uint32_t header_offset;     /* where the entry's local header starts */
} DocsZipEntry;

typedef struct {
    Str bytes;                  /* the whole archive; not owned */
    Vec entries;                /* DocsZipEntry, in the order of the central directory */
} DocsZip;

/* Lists the entries of the archive `bytes`, which must stay alive while the DocsZip is used.
   The list lives in `arena`. Fails when `bytes` is not a zip archive this reader supports. */
[[nodiscard]] bool docs_zip_open(Arena *arena, Str bytes, DocsZip *zip, Error *error);

/* Finds the entry called `name`; nullptr when there is none. */
const DocsZipEntry *docs_zip_find(const DocsZip *zip, Str name);

/* The decompressed contents of `entry`, in `arena`, checked against the entry's CRC-32. */
[[nodiscard]] bool docs_zip_read(Arena *arena, const DocsZip *zip, const DocsZipEntry *entry,
                                 Str *contents, Error *error);
