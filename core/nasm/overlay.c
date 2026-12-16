/*
 * nasm/overlay.c — editor text over the files on disk. See overlay.h.
 */
#include "nasm/overlay.h"

#include "base/file.h"

void nasm_overlay_init(NasmOverlay *overlay, Arena *arena) {
    vec_init(&overlay->texts, arena, sizeof(NasmOverlayText));
}

void nasm_overlay_put(NasmOverlay *overlay, Str path, Str text) {
    Str full = file_full_path(overlay->texts.arena, path);
    for (size_t i = 0; i < overlay->texts.count; i++) {
        NasmOverlayText *entry = vec_at(&overlay->texts, i);
        if (file_same_path(entry->path, full)) {
            entry->text = text;
            return;
        }
    }
    *(NasmOverlayText *)vec_push(&overlay->texts) = (NasmOverlayText){ full, text };
}

bool nasm_overlay_text(const NasmOverlay *overlay, Str path, Str *text) {
    if (overlay == nullptr || overlay->texts.count == 0) {
        return false;
    }
    Str full = file_full_path(overlay->texts.arena, path);
    for (size_t i = 0; i < overlay->texts.count; i++) {
        const NasmOverlayText *entry = vec_at(&overlay->texts, i);
        if (file_same_path(entry->path, full)) {
            *text = entry->text;
            return true;
        }
    }
    return false;
}

bool nasm_overlay_read(Arena *arena, const NasmOverlay *overlay, Str path, Str *text,
                       Error *error) {
    return nasm_overlay_text(overlay, path, text) || file_read_all(arena, path, text, error);
}

bool nasm_overlay_materialize(Arena *arena, const NasmOverlay *overlay, Str source,
                              NasmMaterialized *result, Error *error) {
    *result = (NasmMaterialized){ .source = source, .original = source };
    vec_init(&result->extra_arguments, arena, sizeof(Str));
    Str text;
    if (!nasm_overlay_text(overlay, source, &text)) {
        return true;
    }
    if (!file_make_temp_folder(arena, &result->folder, error)) {
        return false;
    }
    result->source = file_join(arena, result->folder, file_name_of(source));
    if (!file_write_all(result->source, text, error)) {
        file_remove_temp_folder(result->folder);
        result->folder = (Str){ 0 };
        return false;
    }
    /* NASM glues the -I prefix to the included name, so the folder keeps a final slash. */
    *(Str *)vec_push(&result->extra_arguments)
        = str_format(arena, "-I%.*s\\", STR_PRINT(file_folder_of(source)));
    return true;
}

static Str replace_all(Arena *arena, Str text, Str from, Str to) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t start = 0;
    size_t found;
    while (from.length > 0
           && str_find(str_slice(text, start, text.length), from, &found)) {
        str_builder_append(&out, str_slice(text, start, start + found));
        str_builder_append(&out, to);
        start += found + from.length;
    }
    str_builder_append(&out, str_slice(text, start, text.length));
    return str_builder_result(&out);
}

static Str forward_slashes(Arena *arena, Str path) {
    char *copy = arena_alloc(arena, path.length + 1);
    for (size_t i = 0; i < path.length; i++) {
        copy[i] = path.data[i] == '\\' ? '/' : path.data[i];
    }
    return (Str){ copy, path.length };
}

Str nasm_overlay_restore_paths(Arena *arena, const NasmMaterialized *materialized, Str text) {
    if (materialized->folder.length == 0) {
        return text;
    }
    text = replace_all(arena, text, materialized->source, materialized->original);
    return replace_all(arena, text, forward_slashes(arena, materialized->source),
                       forward_slashes(arena, materialized->original));
}

void nasm_overlay_release(const NasmMaterialized *materialized) {
    if (materialized->folder.length > 0) {
        file_remove_temp_folder(materialized->folder);
    }
}
