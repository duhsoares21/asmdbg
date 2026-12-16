/*
 * docs/fetch.c — the download-and-check rules of the documentation sources.
 */
#include "docs/fetch.h"

#include "base/file.h"
#include "base/http.h"
#include "base/process.h"
#include "base/sha256.h"

static const char USER_AGENT[] = "asmdbg-docs";
static const char OFFLINE_HINT[] = "(rode 'asmdbg docs build' com rede)";

Str docs_fetch_folder(Arena *arena) {
    Str folder;
    if (process_environment_variable(arena, STR_LIT("ASMDBG_DOCS_DIR"), &folder)
        && folder.length > 0) {
        return folder;
    }
    Str local;
    if (!process_environment_variable(arena, STR_LIT("LOCALAPPDATA"), &local) || local.length == 0) {
        Str home = STR_LIT("");
        (void)process_environment_variable(arena, STR_LIT("USERPROFILE"), &home);
        local = file_join(arena, home, STR_LIT("AppData\\Local"));
    }
    return file_join(arena, local, STR_LIT("asmdbg\\docs"));
}

static void report(DocsProgress *progress, void *context, Str message) {
    if (progress != nullptr) {
        progress(context, message);
    }
}

/* Whether `path` exists with the SHA-256 `expected`. */
static bool has_pinned_hash(Arena *arena, Str path, Str expected) {
    Str actual;
    Error ignored;
    return sha256_file(arena, path, &actual, &ignored) && str_equal(actual, expected);
}

/* Downloads `url` to `target` through `target.part`, which is renamed only when the SHA-256
   matches; otherwise it is deleted. */
static bool download(Arena *arena, Str url, Str sha256, Str target, Error *error) {
    Str part = str_format(arena, "%.*s.part", STR_PRINT(target));
    Str actual;
    if (!http_download(arena, url, str_from_cstr(USER_AGENT), part, &actual, nullptr, nullptr,
                       error)) {
        error_prefix(error, "falha ao baixar %.*s", STR_PRINT(url));
        return false;
    }
    if (!str_equal(actual, sha256)) {
        FileProblem problem;
        (void)file_delete(part, &problem);
        error_set(error, "%.*s: SHA256 %.*s diferente do fixado %.*s", STR_PRINT(url),
                  STR_PRINT(actual), STR_PRINT(sha256));
        return false;
    }
    return file_replace(part, target, error);
}

/* The file's place on disk: its pinned path below the source's folder, with the URL's '/'
   turned into '\', as Python's pathlib writes it. */
static Str local_path(Arena *arena, Str folder, Str relative) {
    char *copy = arena_alloc(arena, relative.length);
    for (size_t i = 0; i < relative.length; i++) {
        copy[i] = relative.data[i] == '/' ? '\\' : relative.data[i];
    }
    return file_join(arena, folder, (Str){ copy, relative.length });
}

static bool fetch_files(Arena *arena, const DocsSource *source, Str destination, bool offline,
                        DocsProgress *progress, void *context, Error *error) {
    for (size_t i = 0; i < source->file_count; i++) {
        const DocsSourceFile *file = &source->files[i];
        Str relative = str_from_cstr(file->path);
        Str sha256 = str_from_cstr(file->sha256);
        Str target = local_path(arena, destination, relative);
        if (has_pinned_hash(arena, target, sha256)) {
            continue;
        }
        if (offline) {
            error_set(error, "%s/%s %s %s", source->filename, file->path,
                      file_exists(target) ? "com SHA256 diferente" : "nao foi baixado ainda",
                      OFFLINE_HINT);
            return false;
        }

        Str url = str_format(arena, "%s%s", file->base_url, file->path);
        if (!file_make_folders(file_folder_of(target), error)) {
            return false;
        }
        report(progress, context, str_format(arena, "baixando %.*s", STR_PRINT(url)));
        if (!download(arena, url, sha256, target, error)) {
            return false;
        }
    }
    return true;
}

bool docs_fetch(Arena *arena, const DocsSource *source, Str folder, bool offline,
                DocsProgress *progress, void *context, Str *path, Error *error) {
    if (!file_make_folders(folder, error)) {
        return false;
    }
    Str destination = file_join(arena, folder, str_from_cstr(source->filename));
    *path = destination;
    if (source->file_count > 0) {
        return fetch_files(arena, source, destination, offline, progress, context, error);
    }

    Str sha256 = str_from_cstr(source->sha256);
    if (has_pinned_hash(arena, destination, sha256)) {
        return true;
    }
    bool exists = file_exists(destination);
    if (offline && exists) {
        error_set(error, "%.*s: SHA256 diferente do esperado (%s)", STR_PRINT(destination),
                  source->sha256);
        return false;
    }
    if (offline) {
        error_set(error, "%s nao foi baixado ainda %s", source->filename, OFFLINE_HINT);
        return false;
    }

    Str url = str_from_cstr(source->url);
    report(progress, context, str_format(arena, "baixando %.*s", STR_PRINT(url)));
    return download(arena, url, sha256, destination, error);
}
