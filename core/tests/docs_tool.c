/*
 * tests/docs_tool.c — prints what the C documentation code sees, for tests/test_core_docs.py
 * to compare with the Python version (zipfile, zlib, hashlib, asmdbg/docs/sources.py).
 *
 *     docs_tool sources                       the pinned table, one field per line
 *     docs_tool zip ARCHIVE                   name, size and SHA-256 of every entry
 *     docs_tool inflate RAW SIZE              SHA-256 of a raw DEFLATE stream decoded
 *     docs_tool sha256 FILE
 *     docs_tool fetch FOLDER NAME URL SHA256 [--offline]
 *                                             docs_fetch of a one-archive source
 *
 * Failures print "error: MESSAGE" on standard output, so the test can compare them too.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/arena.h"
#include "base/file.h"
#include "base/sha256.h"
#include "docs/fetch.h"
#include "docs/inflate.h"
#include "docs/sources.h"
#include "docs/zip.h"

static int fail(const Error *error) {
    printf("error: %s\n", error->message);
    return 0;
}

static Str sha256_of(Arena *arena, Str bytes) {
    Sha256 sha;
    Error error;
    if (!sha256_begin(&sha, &error)) {
        return STR_LIT("");
    }
    sha256_update(&sha, bytes.data, bytes.length);
    return sha256_finish(&sha, arena);
}

static void print_sources(void) {
    for (size_t i = 0; i < DOCS_SOURCE_COUNT; i++) {
        const DocsSource *s = &DOCS_SOURCES[i];
        const char *fields[][2] = {
            { "key", s->key }, { "title", s->title }, { "version", s->version },
            { "url", s->url }, { "sha256", s->sha256 }, { "filename", s->filename },
            { "license", s->license }, { "license_url", s->license_url },
            { "homepage", s->homepage }, { "attribution", s->attribution },
        };
        for (size_t f = 0; f < sizeof fields / sizeof fields[0]; f++) {
            printf("%s\t%s\t%s\n", s->key, fields[f][0], fields[f][1]);
        }
        for (size_t f = 0; f < s->file_count; f++) {
            printf("%s\tfile\t%s\t%s\t%s\n", s->key, s->files[f].base_url, s->files[f].path,
                   s->files[f].sha256);
        }
    }
}

static int list_zip(Arena *arena, Str path) {
    Str bytes;
    DocsZip zip;
    Error error;
    if (!file_read_all(arena, path, &bytes, &error) || !docs_zip_open(arena, bytes, &zip, &error)) {
        return fail(&error);
    }
    for (size_t i = 0; i < zip.entries.count; i++) {
        const DocsZipEntry *entry = vec_at(&zip.entries, i);
        Str contents;
        if (!docs_zip_read(arena, &zip, entry, &contents, &error)) {
            return fail(&error);
        }
        printf("%.*s\t%zu\t%.*s\n", STR_PRINT(entry->name), contents.length,
               STR_PRINT(sha256_of(arena, contents)));
    }
    return 0;
}

static int inflate_file(Arena *arena, Str path, size_t size) {
    Str compressed;
    Error error;
    if (!file_read_all(arena, path, &compressed, &error)) {
        return fail(&error);
    }
    uint8_t *output = arena_alloc(arena, size);
    if (!docs_inflate(compressed, output, size, &error)) {
        return fail(&error);
    }
    printf("%.*s\n", STR_PRINT(sha256_of(arena, (Str){ (const char *)output, size })));
    return 0;
}

static void print_progress([[maybe_unused]] void *context, Str message) {
    printf("progress: %.*s\n", STR_PRINT(message));
}

static int fetch(Arena *arena, char **argv, bool offline) {
    DocsSource source = {
        .key = "x", .filename = argv[3], .url = argv[4], .sha256 = argv[5],
    };
    Str path;
    Error error;
    if (!docs_fetch(arena, &source, str_from_cstr(argv[2]), offline, print_progress, nullptr,
                    &path, &error)) {
        return fail(&error);
    }
    printf("ok: %.*s\n", STR_PRINT(path));
    return 0;
}

int main(int argc, char **argv) {
    Arena arena;
    arena_init(&arena, 1 << 20);
    int status = 2;
    if (argc == 2 && strcmp(argv[1], "sources") == 0) {
        print_sources();
        status = 0;
    } else if (argc == 3 && strcmp(argv[1], "zip") == 0) {
        status = list_zip(&arena, str_from_cstr(argv[2]));
    } else if (argc == 4 && strcmp(argv[1], "inflate") == 0) {
        status = inflate_file(&arena, str_from_cstr(argv[2]), strtoull(argv[3], nullptr, 10));
    } else if (argc == 3 && strcmp(argv[1], "sha256") == 0) {
        Str hex;
        Error error;
        status = sha256_file(&arena, str_from_cstr(argv[2]), &hex, &error)
                 ? printf("%.*s\n", STR_PRINT(hex)), 0
                 : fail(&error);
    } else if ((argc == 6 || (argc == 7 && strcmp(argv[6], "--offline") == 0))
               && strcmp(argv[1], "fetch") == 0) {
        status = fetch(&arena, argv, argc == 7);
    } else {
        fprintf(stderr, "usage: see the comment at the top of docs_tool.c\n");
    }
    arena_free(&arena);
    return status;
}
