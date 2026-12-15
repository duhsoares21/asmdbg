/*
 * base/glob.c — matching names against patterns, and finding files by pattern.
 *
 * The matcher walks pattern and text together. On a '*' it remembers where it was, tries to
 * match the rest with the '*' taking nothing, and on a mismatch comes back and lets the '*'
 * take one more character. Only the last '*' needs remembering: whatever an earlier one
 * took, a later one can absorb, so this never has to back up further.
 */
#include "base/glob.h"

#include <stdlib.h>

#include "base/file.h"

static char fold(char c, bool ignore_case) {
    return ignore_case && c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

/* Whether the set starting at pattern[at] (just after '[') has a closing ']'; stores the
   position of that ']' in `close`. A ']' right after "[" or "[!" belongs to the set. */
static bool find_set_end(Str pattern, size_t at, size_t *close) {
    if (at < pattern.length && pattern.data[at] == '!') {
        at += 1;
    }
    if (at < pattern.length && pattern.data[at] == ']') {
        at += 1;
    }
    while (at < pattern.length && pattern.data[at] != ']') {
        at += 1;
    }
    *close = at;
    return at < pattern.length;
}

/* Whether `c` is in the set pattern[begin..end) (the part between '[' and ']'). */
static bool set_contains(Str pattern, size_t begin, size_t end, char c, bool ignore_case) {
    bool negated = pattern.data[begin] == '!';
    if (negated) {
        begin += 1;
    }
    bool found = false;
    size_t at = begin;
    while (at < end) {
        char low = fold(pattern.data[at], ignore_case);
        char high = low;
        if (at + 2 < end && pattern.data[at + 1] == '-') {
            high = fold(pattern.data[at + 2], ignore_case);
            at += 3;
        } else {
            at += 1;
        }
        if ((unsigned char)low <= (unsigned char)c && (unsigned char)c <= (unsigned char)high) {
            found = true;
        }
    }
    return found != negated;
}

/* Matches one pattern element at pattern[*at] (not '*') against the character `c`; on a
   match, moves *at past the element. */
static bool match_one(Str pattern, size_t *at, char c, bool ignore_case) {
    char p = pattern.data[*at];
    size_t close;
    if (p == '[' && find_set_end(pattern, *at + 1, &close)) {
        if (!set_contains(pattern, *at + 1, close, c, ignore_case)) {
            return false;
        }
        *at = close + 1;
        return true;
    }
    if (p != '?' && fold(p, ignore_case) != c) {
        return false;
    }
    *at += 1;
    return true;
}

bool glob_match(Str pattern, Str text, bool ignore_case) {
    size_t p = 0;
    size_t t = 0;
    bool has_star = false;
    size_t star_pattern = 0;    /* the pattern position after the last '*' */
    size_t star_text = 0;       /* how far that '*' has taken the text */
    while (t < text.length) {
        if (p < pattern.length && pattern.data[p] == '*') {
            has_star = true;
            p += 1;
            star_pattern = p;
            star_text = t;
            continue;
        }
        if (p < pattern.length && match_one(pattern, &p, fold(text.data[t], ignore_case),
                                            ignore_case)) {
            t += 1;
            continue;
        }
        if (!has_star) {
            return false;
        }
        star_text += 1;
        p = star_pattern;
        t = star_text;
    }
    while (p < pattern.length && pattern.data[p] == '*') {
        p += 1;
    }
    return p == pattern.length;
}

bool glob_is_pattern(Str text) {
    for (size_t i = 0; i < text.length; i++) {
        char c = text.data[i];
        if (c == '*' || c == '?' || c == '[') {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ files */

static Vec split_parts(Arena *arena, Str pattern) {
    Vec parts;
    vec_init(&parts, arena, sizeof(Str));
    size_t start = 0;
    for (size_t at = 0; at <= pattern.length; at++) {
        if (at == pattern.length || pattern.data[at] == '/' || pattern.data[at] == '\\') {
            if (at > start) {
                *(Str *)vec_push(&parts) = str_slice(pattern, start, at);
            }
            start = at + 1;
        }
    }
    return parts;
}

static void collect(Arena *arena, Str folder, const Vec *parts, size_t index, Vec *found);

/* "**": this folder and every folder below it continue with the next part. */
static void collect_any_depth(Arena *arena, Str folder, const Vec *parts, size_t index,
                              Vec *found) {
    collect(arena, folder, parts, index + 1, found);
    Vec entries = file_list_folder(arena, folder);
    for (size_t i = 0; i < entries.count; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        if (entry->is_folder) {
            collect_any_depth(arena, file_join(arena, folder, entry->name), parts, index, found);
        }
    }
}

static void collect(Arena *arena, Str folder, const Vec *parts, size_t index, Vec *found) {
    if (index == parts->count) {
        *(Str *)vec_push(found) = folder;
        return;
    }
    Str part = *(Str *)vec_at(parts, index);
    bool is_last = index + 1 == parts->count;
    if (str_equal(part, STR_LIT("**"))) {
        collect_any_depth(arena, folder, parts, index, found);
        return;
    }
    if (!glob_is_pattern(part)) {
        Str path = file_join(arena, folder, part);
        if (file_is_folder(path) || (is_last && file_exists(path))) {
            collect(arena, path, parts, index + 1, found);
        }
        return;
    }
    Vec entries = file_list_folder(arena, folder);
    for (size_t i = 0; i < entries.count; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        if ((is_last || entry->is_folder) && glob_match(part, entry->name, true)) {
            collect(arena, file_join(arena, folder, entry->name), parts, index + 1, found);
        }
    }
}

Vec glob_files(Arena *arena, Str folder, Str pattern) {
    Vec found;
    vec_init(&found, arena, sizeof(Str));
    Vec parts = split_parts(arena, pattern);
    if (file_is_absolute(pattern)) {
        /* The drive (or \\server\share) is the starting folder; the rest are the parts. */
        Str first = *(Str *)vec_at(&parts, 0);
        folder = str_slice(pattern, 0, (size_t)(first.data - pattern.data) + first.length + 1);
        Vec rest;
        vec_init(&rest, arena, sizeof(Str));
        for (size_t i = 1; i < parts.count; i++) {
            *(Str *)vec_push(&rest) = *(Str *)vec_at(&parts, i);
        }
        parts = rest;
    }
    collect(arena, folder, &parts, 0, &found);
    return found;
}

/* A separator sorts before any other character, which makes comparing whole paths the
   same as comparing them part by part ("a\b" before "a-c", as ["a", "b"] < ["a-c"]). */
static int path_order_key(char c) {
    if (c == '\\' || c == '/') {
        return -1;
    }
    return (unsigned char)fold(c, true);
}

static int compare_paths(const void *left, const void *right) {
    const Str *a = left;
    const Str *b = right;
    size_t length = a->length < b->length ? a->length : b->length;
    for (size_t i = 0; i < length; i++) {
        int difference = path_order_key(a->data[i]) - path_order_key(b->data[i]);
        if (difference != 0) {
            return difference;
        }
    }
    return (a->length > b->length) - (a->length < b->length);
}

void glob_sort_paths(Vec *paths) {
    qsort(paths->items, paths->count, sizeof(Str), compare_paths);
}
