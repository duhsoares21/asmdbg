/*
 * server/c_navigate.c — definitions and usages in the project's C. See c_navigate.h.
 */
#include "server/c_navigate.h"

#include "base/error.h"
#include "base/file.h"

void c_navigation_build(CNavigation *navigation, Arena *arena, const Vec *paths) {
    vec_init(&navigation->files, arena, sizeof(CNavFile));
    for (size_t i = 0; i < paths->count; i++) {
        Str path = *(Str *)vec_at(paths, i);
        Str text;
        Error error;
        if (!file_read_all(arena, path, &text, &error)) {
            continue;
        }
        CNavFile *file = vec_push(&navigation->files);
        c_declarations_read(&file->file, arena, path, text);
        vec_init(&file->line_starts, arena, sizeof(size_t));
        *(size_t *)vec_push(&file->line_starts) = 0;
        for (size_t at = 0; at < text.length; at++) {
            if (text.data[at] == '\n') {
                *(size_t *)vec_push(&file->line_starts) = at + 1;
            }
        }
    }
}

/* ------------------------------------------------------------------ places */

static Str line_text(const CNavFile *file, int line) {
    if (line < 1 || (size_t)line > file->line_starts.count) {
        return (Str){ 0 };
    }
    Str text = file->file.text;
    size_t start = *(size_t *)vec_at(&file->line_starts, (size_t)line - 1);
    size_t end = start;
    while (end < text.length && text.data[end] != '\n' && text.data[end] != '\r') {
        end += 1;
    }
    return str_slice(text, start, end);
}

/* How many characters the first `bytes` bytes of UTF-8 text hold. */
static int characters(Str text, size_t bytes) {
    int count = 0;
    for (size_t i = 0; i < bytes && i < text.length; i++) {
        count += ((unsigned char)text.data[i] & 0xC0) != 0x80;
    }
    return count;
}

static const CToken *token_of(const CNavFile *file, size_t token) {
    return vec_at(&file->file.tokens, token);
}

static int token_column(const CNavFile *file, const CToken *token) {
    return characters(line_text(file, token->line), (size_t)token->column);
}

void c_navigation_place(const CNavFile *file, const CDeclaration *declaration, int *line,
                        int *column) {
    const CToken *token = token_of(file, declaration->token);
    *line = token->line;
    *column = token_column(file, token);
}

const char *c_navigation_scope_name(const CDeclaration *declaration) {
    return declaration->kind == CDECL_MEMBER ? "member"
           : !declaration->is_file_level     ? "local"
           : declaration->is_static          ? "file"
                                             : "global";
}

/* ------------------------------------------------------------------ resolving */

static bool is_member_access(const CNavFile *file, size_t token) {
    if (token == 0) {
        return false;
    }
    const CToken *before = token_of(file, token - 1);
    return c_token_is(before, ".") || c_token_is(before, "->");
}

static int kind_rank(CDeclKind kind) {
    switch (kind) {
    case CDECL_FUNCTION:
    case CDECL_VARIABLE:
    case CDECL_MEMBER:
    case CDECL_PARAMETER:
        return 0;
    case CDECL_TYPE:
    case CDECL_ENUMERATOR:
        return 1;
    case CDECL_DEFINE:
        return 2;
    case CDECL_PROTOTYPE:
    case CDECL_EXTERN:
        return 3;
    }
    return 4;
}

static int compare_str(Str a, Str b) {
    size_t common = a.length < b.length ? a.length : b.length;
    for (size_t i = 0; i < common; i++) {
        if (a.data[i] != b.data[i]) {
            return (unsigned char)a.data[i] < (unsigned char)b.data[i] ? -1 : 1;
        }
    }
    return (a.length > b.length) - (a.length < b.length);
}

/* Definitions first; then the file asked about; then by file and position. */
static bool ranks_after(const CNavDeclaration *a, const CNavDeclaration *b, const CNavFile *here) {
    int x = kind_rank(a->declaration->kind);
    int y = kind_rank(b->declaration->kind);
    if (x != y) {
        return x > y;
    }
    bool a_here = a->file == here;
    bool b_here = b->file == here;
    if (a_here != b_here) {
        return b_here;
    }
    int order = compare_str(a->file->file.path, b->file->file.path);
    return order != 0 ? order > 0 : a->declaration->token > b->declaration->token;
}

static void add_ranked(Vec *list, CNavDeclaration item, const CNavFile *here) {
    size_t at = list->count;
    vec_push(list);
    CNavDeclaration *items = list->items;
    while (at > 0 && ranks_after(&items[at - 1], &item, here)) {
        items[at] = items[at - 1];
        at -= 1;
    }
    items[at] = item;
}

/* The file-level declarations of result->name seen from `file` at `position` (from no file:
   only what every file sees). */
static void add_file_level(const CNavigation *navigation, const CNavFile *file, size_t position,
                           CNavResult *result) {
    result->scope = CNAV_FILE_LEVEL;
    for (size_t f = 0; f < navigation->files.count; f++) {
        const CNavFile *other = vec_at(&navigation->files, f);
        for (size_t d = 0; d < other->file.declarations.count; d++) {
            const CDeclaration *declaration = vec_at(&other->file.declarations, d);
            bool is_seen = other == file || other->file.is_header
                           || (!declaration->is_static && declaration->kind != CDECL_DEFINE);
            if (!declaration->is_file_level || declaration->kind == CDECL_MEMBER || !is_seen
                || !str_equal(declaration->name, result->name)) {
                continue;
            }
            if (other == file && declaration->kind == CDECL_DEFINE
                && position < declaration->visible_from) {
                continue;               /* a macro defined further down */
            }
            add_ranked(&result->declarations, (CNavDeclaration){ other, declaration }, file);
            bool is_object = declaration->kind == CDECL_FUNCTION
                             || declaration->kind == CDECL_PROTOTYPE
                             || declaration->kind == CDECL_VARIABLE
                             || declaration->kind == CDECL_EXTERN;
            result->is_shared = result->is_shared || (is_object && !declaration->is_static);
            result->has_body = result->has_body || declaration->kind == CDECL_FUNCTION
                               || declaration->kind == CDECL_VARIABLE;
        }
    }
}

/* What the token `token` of `file` names; the declarations go to `result`, empty when none. */
static void resolve_token(const CNavigation *navigation, Arena *arena, const CNavFile *file,
                          size_t token, CNavResult *result) {
    Str name = token_of(file, token)->text;
    *result = (CNavResult){ .name = name };
    vec_init(&result->declarations, arena, sizeof(CNavDeclaration));
    bool is_member = is_member_access(file, token);
    for (size_t d = 0; d < file->file.declarations.count && !is_member; d++) {
        const CDeclaration *declaration = vec_at(&file->file.declarations, d);
        is_member = declaration->token == token && declaration->kind == CDECL_MEMBER;
    }
    if (is_member) {
        result->scope = CNAV_MEMBER;
        for (size_t f = 0; f < navigation->files.count; f++) {
            const CNavFile *other = vec_at(&navigation->files, f);
            for (size_t d = 0; d < other->file.declarations.count; d++) {
                const CDeclaration *declaration = vec_at(&other->file.declarations, d);
                if (declaration->kind == CDECL_MEMBER && str_equal(declaration->name, name)) {
                    CNavDeclaration item = { other, declaration };
                    add_ranked(&result->declarations, item, file);
                }
            }
        }
        return;
    }
    size_t position = c_file_position(&file->file, token);
    const CDeclaration *local = nullptr;
    for (size_t d = 0; d < file->file.declarations.count; d++) {
        const CDeclaration *declaration = vec_at(&file->file.declarations, d);
        if (!declaration->is_file_level && str_equal(declaration->name, name)
            && declaration->visible_from <= position && position < declaration->visible_to
            && (local == nullptr || declaration->visible_from >= local->visible_from)) {
            local = declaration;
        }
    }
    if (local != nullptr) {
        result->scope = CNAV_LOCAL;
        *(CNavDeclaration *)vec_push(&result->declarations) = (CNavDeclaration){ file, local };
        return;
    }
    add_file_level(navigation, file, position, result);
}

static const CNavFile *find_file(const CNavigation *navigation, Str path) {
    for (size_t f = 0; f < navigation->files.count; f++) {
        const CNavFile *file = vec_at(&navigation->files, f);
        if (file_same_path(file->file.path, path)) {
            return file;
        }
    }
    return nullptr;
}

bool c_navigation_resolve(const CNavigation *navigation, Arena *arena, Str file, int line,
                          int column, Str word, CNavResult *result) {
    const CNavFile *here = find_file(navigation, file);
    if (here == nullptr || c_is_keyword(word)) {
        return false;
    }
    bool has_token = false;
    size_t found = 0;
    for (size_t t = 0; t < here->file.tokens.count; t++) {
        const CToken *token = token_of(here, t);
        if (token->line != line || token->kind != CTOKEN_NAME || !str_equal(token->text, word)) {
            if (token->line > line) {
                break;
            }
            continue;
        }
        int start = token_column(here, token);
        bool is_under = column >= start && column <= start + characters(word, word.length);
        if (!has_token || is_under) {
            found = t;
        }
        has_token = true;
        if (column < 0 || is_under) {
            break;
        }
    }
    if (!has_token) {
        return false;
    }
    resolve_token(navigation, arena, here, found, result);
    return result->declarations.count > 0;
}

bool c_navigation_shared(const CNavigation *navigation, Arena *arena, Str name,
                         CNavResult *result) {
    *result = (CNavResult){ .name = name };
    vec_init(&result->declarations, arena, sizeof(CNavDeclaration));
    add_file_level(navigation, nullptr, 0, result);
    return result->is_shared;
}

/* ------------------------------------------------------------------ usages */

static bool is_same(const CNavResult *a, const CNavResult *b) {
    if (a->scope != b->scope || b->declarations.count == 0) {
        return false;
    }
    if (a->scope != CNAV_LOCAL) {
        return true;                    /* the same name at the same level */
    }
    const CNavDeclaration *x = vec_at(&a->declarations, 0);
    const CNavDeclaration *y = vec_at(&b->declarations, 0);
    return x->declaration == y->declaration;
}

static bool is_declaration_of(const CNavResult *result, const CNavFile *file, size_t token) {
    for (size_t d = 0; d < result->declarations.count; d++) {
        const CNavDeclaration *item = vec_at(&result->declarations, d);
        if (item->file == file && item->declaration->token == token) {
            return true;
        }
    }
    return false;
}

/* Whether the result's names are all static in one .c file: no other file sees them. */
static const CNavFile *only_file(const CNavResult *result) {
    const CNavFile *file = nullptr;
    for (size_t d = 0; d < result->declarations.count; d++) {
        const CNavDeclaration *item = vec_at(&result->declarations, d);
        bool is_private = result->scope == CNAV_LOCAL
                          || (result->scope == CNAV_FILE_LEVEL && !item->file->file.is_header
                              && (item->declaration->is_static
                                  || item->declaration->kind == CDECL_DEFINE));
        if (!is_private || (file != nullptr && file != item->file)) {
            return nullptr;
        }
        file = item->file;
    }
    return file;
}

static Str strip(Str text) {
    size_t begin = 0;
    size_t end = text.length;
    while (begin < end && str_is_space(text.data[begin])) {
        begin += 1;
    }
    while (end > begin && str_is_space(text.data[end - 1])) {
        end -= 1;
    }
    return str_slice(text, begin, end);
}

Vec c_navigation_usages(const CNavigation *navigation, Arena *arena, const CNavResult *result,
                        size_t limit, bool *truncated) {
    Vec usages;
    vec_init(&usages, arena, sizeof(CNavUsage));
    *truncated = false;
    const CNavFile *only = only_file(result);
    for (size_t f = 0; f < navigation->files.count && !*truncated; f++) {
        const CNavFile *file = vec_at(&navigation->files, f);
        if (only != nullptr && file != only) {
            continue;
        }
        for (size_t t = 0; t < file->file.tokens.count; t++) {
            const CToken *token = token_of(file, t);
            if (token->kind != CTOKEN_NAME || !str_equal(token->text, result->name)) {
                continue;
            }
            CNavResult here;
            resolve_token(navigation, arena, file, t, &here);
            if (!is_same(result, &here)) {
                continue;
            }
            if (usages.count == limit) {
                *truncated = true;
                break;
            }
            int column = token_column(file, token);
            *(CNavUsage *)vec_push(&usages) = (CNavUsage){
                .file = file->file.path, .line = token->line, .column = column,
                .length = characters(token->text, token->text.length),
                .text = strip(line_text(file, token->line)),
                .is_definition = is_declaration_of(result, file, t) };
        }
    }
    return usages;
}
