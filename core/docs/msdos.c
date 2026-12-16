/*
 * docs/msdos.c — the MS-DOS 2.0 importer. See msdos.h.
 */
#include "docs/msdos.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "docs/source_page.h"
#include "docs/text.h"
#include "dos/cp437.h"

static const char LIBRARY[] = "dos";

/* The other documents: file in v2.0/bin, page id, title. */
static const char *const DOCUMENTS[][3] = {
    { "INT24.DOC", "int24", "INT 24h hard error handler (MS-DOS 2.0)" },
    { "DEVDRIV.DOC", "devdriv", "Installable device drivers (MS-DOS 2.0)" },
    { "ANSI.DOC", "ansi", "ANSI escape sequences (ANSI.SYS, MS-DOS 2.0)" },
    { "CONFIG.DOC", "config", "CONFIG.SYS (MS-DOS 2.0)" },
    { "UTILITY.DOC", "utility", "Utility extensions (MS-DOS 2.0)" },
    { "INCOMP.DOC", "incomp", "Incompatibilities with MS-DOS 1.x (MS-DOS 2.0)" },
};

/* A name SYSCALL.DOC uses (upper case, without '_') -> the EQU of DOSSYM.ASM, where dropping
   the '_' and the case is not enough. */
static const char *const SYSCALL_EQUS[][2] = {
    { "DUP", "XDUP" },                       { "DUP2", "XDUP2" },
    { "GETFREESPACE", "GET_DRIVE_FREESPACE" }, { "GETINDOSF", "GET_INDOS_FLAG" },
    { "GETVECTOR", "GET_INTERRUPT_VECTOR" }, { "GETVERIFYFLAG", "GET_VERIFY_ON_WRITE" },
    { "FILETIMES", "FILE_TIMES" },           { "FINDFIRST", "FIND_FIRST" },
    { "FINDNEXT", "FIND_NEXT" },             { "SETBLOCK", "SETBLOCK" },
    { "EXEC", "EXEC" },                      { "EXIT", "EXIT" },
    { "WAIT", "WAIT" },                      { "RENAME", "RENAME" },
    { "DEALLOC", "DEALLOC" },                { "KEEPPROCESS", "KEEP_PROCESS" },
};

static constexpr size_t DOCUMENT_COUNT = sizeof DOCUMENTS / sizeof DOCUMENTS[0];

static bool char_at(Str text, size_t at, char c) {
    return at < text.length && text.data[at] == c;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_hex_digit(char c) {
    return is_digit(c) || (c >= 'A' && c <= 'F');
}

static size_t skip_spaces(Str text, size_t at) {
    size_t length;
    while ((length = docs_text_space_length(text, at)) > 0) {
        at += length;
    }
    return at;
}

static size_t skip_blanks(Str text, size_t at) {
    while (char_at(text, at, ' ') || char_at(text, at, '\t')) {
        at += 1;
    }
    return at;
}

static size_t word_end(Str text, size_t at) {
    while (at < text.length && str_is_word_char(text.data[at])) {
        at += 1;
    }
    return at;
}

static size_t line_end(Str text, size_t at) {
    while (at < text.length && text.data[at] != '\n') {
        at += 1;
    }
    return at;
}

static Str without_underscores(Arena *arena, Str text) {
    return docs_text_replace(arena, text, STR_LIT("_"), STR_LIT(""));
}

static bool read_file(Arena *arena, Str folder, const char *name, Str *text, Error *error) {
    Str bytes;
    if (!file_read_all(arena, file_join(arena, folder, str_from_cstr(name)), &bytes, error)) {
        return false;
    }
    *text = dos_cp437_decode(arena, bytes);
    return true;
}

/* The pages of a document: the text between form feeds, each line without trailing spaces,
   the blank lines at both ends dropped; empty pages left out. */
static Vec document_pages(Arena *arena, Str text) {
    text = docs_text_replace(arena, text, STR_LIT("\r\n"), STR_LIT("\n"));
    Vec pages;
    vec_init(&pages, arena, sizeof(Str));
    size_t chunk_start = 0;
    for (size_t at = 0; at <= text.length; at++) {
        if (at < text.length && text.data[at] != '\f') {
            continue;
        }
        Str chunk = str_slice(text, chunk_start, at);
        chunk_start = at + 1;
        Vec lines;
        vec_init(&lines, arena, sizeof(Str));
        size_t start = 0;
        for (size_t i = 0; i <= chunk.length; i++) {
            if (i == chunk.length || chunk.data[i] == '\n') {
                *(Str *)vec_push(&lines) = docs_text_rstrip(str_slice(chunk, start, i));
                start = i + 1;
            }
        }
        size_t first = 0;
        size_t last = lines.count;
        while (first < last && ((Str *)vec_at(&lines, first))->length == 0) {
            first += 1;
        }
        while (last > first && ((Str *)vec_at(&lines, last - 1))->length == 0) {
            last -= 1;
        }
        if (first == last) {
            continue;
        }
        StrBuilder page;
        str_builder_init(&page, arena);
        for (size_t i = first; i < last; i++) {
            if (i > first) {
                str_builder_append_char(&page, '\n');
            }
            str_builder_append(&page, *(Str *)vec_at(&lines, i));
        }
        *(Str *)vec_push(&pages) = str_builder_result(&page);
    }
    return pages;
}

/* ------------------------------------------------------------------ DOSSYM.ASM */

/* One "NAME EQU NUMBER ; comment" of DOSSYM.ASM, matched from the line start `at` as
   ^\s*(\w+)\s+EQU\s+(\d+)\s*(;.*)?$ in MULTILINE mode. The white space after the number may
   run over line ends: a comment on a later line still counts as the comment, and without one
   the match ends at the last line end of that white space. */
typedef struct {
    Str name;
    Str number;
    Str comment;                /* empty: none */
    size_t end;
} Equ;

static bool match_equ(Str text, size_t at, Equ *equ) {
    size_t name = skip_spaces(text, at);
    size_t name_stop = word_end(text, name);
    size_t keyword = skip_spaces(text, name_stop);
    if (name_stop == name || keyword == name_stop
        || !str_starts_with(str_slice(text, keyword, text.length), STR_LIT("EQU"))) {
        return false;
    }
    size_t number = skip_spaces(text, keyword + 3);
    size_t number_stop = number;
    while (number_stop < text.length && is_digit(text.data[number_stop])) {
        number_stop += 1;
    }
    if (number == keyword + 3 || number_stop == number) {
        return false;
    }
    *equ = (Equ){ .name = str_slice(text, name, name_stop),
                  .number = str_slice(text, number, number_stop), .comment = STR_LIT("") };
    size_t after = skip_spaces(text, number_stop);
    if (char_at(text, after, ';')) {
        equ->end = line_end(text, after);
        equ->comment = str_slice(text, after, equ->end);
        return true;
    }
    if (after == text.length) {
        equ->end = after;
        return true;
    }
    for (size_t k = after; k-- > number_stop;) {
        if (text.data[k] == '\n') {
            equ->end = k;
            return true;
        }
    }
    return false;
}

/* A system call's comment: ";  number  HEX" (;\s*\d+\s+[0-9A-F]+\b). */
static bool is_call_comment(Str comment) {
    size_t at = skip_spaces(comment, 1);
    size_t digits = at;
    while (digits < comment.length && is_digit(comment.data[digits])) {
        digits += 1;
    }
    size_t hex = skip_spaces(comment, digits);
    size_t hex_end = hex;
    while (hex_end < comment.length && is_hex_digit(comment.data[hex_end])) {
        hex_end += 1;
    }
    return digits > at && hex > digits && hex_end > hex
           && (hex_end == comment.length || !str_is_word_char(comment.data[hex_end]));
}

/* The EQUs of the system calls: from "ABORT EQU 0" on, those with a call comment. Names in
   upper case -> int *; a repeated name keeps its first place and takes the last value. */
static Map syscall_numbers(Arena *arena, Str text) {
    Map numbers;
    map_init(&numbers, arena);
    bool started = false;
    size_t at = 0;
    while (at <= text.length) {
        Equ equ;
        if (!match_equ(text, at, &equ)) {
            size_t next = line_end(text, at);
            if (next == text.length) {
                break;
            }
            at = next + 1;
            continue;
        }
        Str name = str_upper(arena, equ.name);
        started = started || str_equal(name, STR_LIT("ABORT"));
        if (started && equ.comment.length > 0 && is_call_comment(equ.comment)) {
            int *value = arena_alloc(arena, sizeof(int));
            *value = atoi(str_to_cstr(arena, equ.number));
            map_put(&numbers, name, value);
        }
        at = equ.end;
        if (at > 0 && text.data[at - 1] != '\n') {
            size_t next = line_end(text, at);
            if (next == text.length) {
                break;
            }
            at = next + 1;
        }
    }
    return numbers;
}

static const char *listed_equ(Str squashed) {
    for (size_t i = 0; i < sizeof SYSCALL_EQUS / sizeof SYSCALL_EQUS[0]; i++) {
        if (str_equal(squashed, str_from_cstr(SYSCALL_EQUS[i][0]))) {
            return SYSCALL_EQUS[i][1];
        }
    }
    return nullptr;
}

/* The EQU of a call named in SYSCALL.DOC: the listed one, the name itself, or the name
   without '_'; `squashed` also tries every EQU without its '_' (the first wins for the name,
   the last for the number, as in Python). Empty when none matches. */
static Str equ_of(Arena *arena, const Map *numbers, Str name, bool for_number) {
    Str key = str_upper(arena, name);
    Str squashed = without_underscores(arena, key);
    const char *listed = listed_equ(squashed);
    Str candidates[3] = { listed != nullptr ? str_from_cstr(listed) : STR_LIT(""), key, squashed };
    for (size_t i = 0; i < (for_number ? 3u : 2u); i++) {
        if (candidates[i].length > 0 && map_get(numbers, candidates[i]) != nullptr) {
            return candidates[i];
        }
    }
    Str found = STR_LIT("");
    for (size_t i = 0; i < numbers->entries.count; i++) {
        Str equ = ((MapEntry *)vec_at(&numbers->entries, i))->key;
        if (str_equal(without_underscores(arena, equ), squashed)) {
            found = equ;
            if (!for_number) {
                break;
            }
        }
    }
    return found.length > 0 || for_number ? found : key;
}

/* ------------------------------------------------------------------ SYSCALL.DOC */

/* The "Name: * NAME - summary" line of a call's page (^[ \t]*Name:[ \t]*\*?[ \t]*(\w+)[ \t]*-
   [ \t]*(.+?)\n\s*\n, DOTALL): the summary runs to the first blank line. A page without one
   is part of the introduction. */
static bool read_call_header(Arena *arena, Str chunk, Str *name, Str *summary) {
    Str text = str_format(arena, "%.*s\n\n", STR_PRINT(chunk));
    for (size_t line = 0; line < text.length; line = line_end(text, line) + 1) {
        size_t at = skip_blanks(text, line);
        if (!str_starts_with(str_slice(text, at, text.length), STR_LIT("Name:"))) {
            continue;
        }
        at = skip_blanks(text, at + 5);
        at = skip_blanks(text, char_at(text, at, '*') ? at + 1 : at);
        size_t name_end = word_end(text, at);
        size_t dash = skip_blanks(text, name_end);
        if (name_end == at || !char_at(text, dash, '-')) {
            continue;
        }
        size_t start = skip_blanks(text, dash + 1);
        for (size_t end = start + 1; end < text.length; end++) {
            if (text.data[end] != '\n') {
                continue;
            }
            size_t gap = end + 1;
            bool has_line_end = false;
            size_t length;
            while ((length = docs_text_space_length(text, gap)) > 0 && !has_line_end) {
                has_line_end = text.data[gap] == '\n';
                gap += length;
            }
            if (has_line_end) {
                *name = str_slice(text, at, name_end);
                Str words = str_slice(text, start, end);
                *summary = docs_text_strip(docs_text_replace_spaces(arena, words, STR_LIT(" ")));
                return true;
            }
        }
    }
    return false;
}

static void add_span(Vec *spans, Str text, DocsFormat format, Str link) {
    *(DocsSpan *)vec_push(spans) = (DocsSpan){ text, format, link };
}

static DocsBlock *title_block(Arena *arena, Str title) {
    DocsBlock *heading = docs_block_new(arena, DOCS_BLOCK_HEADING);
    heading->level = 1;
    add_span(&heading->spans, title, DOCS_FORMAT_PLAIN, STR_LIT(""));
    return heading;
}

static DocsBlock *text_block(Arena *arena, Str text) {
    DocsBlock *code = docs_block_new(arena, DOCS_BLOCK_CODE);
    code->language = STR_LIT("text");
    code->text = text;
    return code;
}

static DocsBlock *link_paragraph(Arena *arena, Str text, Str link) {
    DocsBlock *paragraph = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    add_span(&paragraph->spans, text, DOCS_FORMAT_PLAIN, link);
    return paragraph;
}

static Vec *one_block_item(Arena *arena, DocsBlock *block) {
    Vec *item = arena_alloc(arena, sizeof(Vec));
    vec_init(item, arena, sizeof(DocsBlock *));
    *(DocsBlock **)vec_push(item) = block;
    return item;
}

static void add_keyword(Arena *arena, DocsSourcePage *page, const char *format, Str text) {
    *(Str *)vec_push(&page->keywords) = str_format(arena, format, STR_PRINT(text));
}

typedef struct {
    bool has_number;
    int number;
    Str name;
    Str summary;
    Str id;
    size_t order;               /* place in SYSCALL.DOC: keeps the sort stable */
} Call;

static DocsSourcePage *call_page(Arena *arena, const Map *numbers, Str chunk, Call *call) {
    Str where = call->has_number ? str_format(arena, "INT 21h, AH = %02Xh", call->number)
                                 : STR_LIT("INT 21h");
    Str title = str_format(arena, "%.*s - %.*s", STR_PRINT(call->name), STR_PRINT(call->summary));
    DocsSourcePage *page = docs_source_page_new(arena, call->id, str_from_cstr(LIBRARY), title,
                                                STR_LIT("syscall"));
    page->signature = where;
    page->parent = STR_LIT("dos/syscall");
    Str lower = str_lower(arena, call->name);
    add_keyword(arena, page, "!%.*s", lower);
    add_keyword(arena, page, "@%.*s", lower);
    if (call->has_number) {
        Str hex = str_format(arena, "%02x", call->number);
        add_keyword(arena, page, "@ah=%.*sh", hex);
        add_keyword(arena, page, "@int 21h/ah=%.*sh", hex);
        add_keyword(arena, page, "~%.*sh", str_upper(arena, hex));
    }
    *(DocsBlock **)vec_push(&page->blocks) = title_block(arena, title);
    DocsBlock *where_block = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    add_span(&where_block->spans, where, DOCS_FORMAT_BOLD, STR_LIT(""));
    Str detail = STR_LIT("");
    if (call->has_number) {
        Str equ = equ_of(arena, numbers, call->name, false);
        detail = str_format(arena, " (function %d, DOSSYM.ASM: %.*s)", call->number,
                            STR_PRINT(equ));
    }
    add_span(&where_block->spans, detail, DOCS_FORMAT_PLAIN, STR_LIT(""));
    *(DocsBlock **)vec_push(&page->blocks) = where_block;
    *(DocsBlock **)vec_push(&page->blocks) = text_block(arena, chunk);
    return page;
}

/* Calls with a number first, by number, then by name. */
static int compare_calls(const void *a, const void *b) {
    const Call *x = a;
    const Call *y = b;
    if (x->has_number != y->has_number) {
        return x->has_number ? -1 : 1;
    }
    if (x->has_number && x->number != y->number) {
        return x->number < y->number ? -1 : 1;
    }
    size_t common = x->name.length < y->name.length ? x->name.length : y->name.length;
    int order = common > 0 ? memcmp(x->name.data, y->name.data, common) : 0;
    if (order != 0 || x->name.length != y->name.length) {
        return order != 0 ? order : x->name.length < y->name.length ? -1 : 1;
    }
    return (x->order > y->order) - (x->order < y->order);
}

static DocsSourcePage *calls_chapter(Arena *arena, Vec *calls, const Vec *introduction) {
    static const char TITLE[] = "MS-DOS 2.0 System Calls Reference";
    qsort(calls->items, calls->count, sizeof(Call), compare_calls);
    DocsSourcePage *page = docs_source_page_new(arena, STR_LIT("dos/syscall"),
                                                str_from_cstr(LIBRARY), STR_LIT(TITLE),
                                                STR_LIT("chapter"));
    page->parent = STR_LIT("dos/index");
    static const char *const KEYWORDS[] = { "!syscall", "@system calls", "@int 21h", "~int 21h" };
    for (size_t i = 0; i < 4; i++) {
        *(Str *)vec_push(&page->keywords) = str_from_cstr(KEYWORDS[i]);
    }
    *(DocsBlock **)vec_push(&page->blocks) = title_block(arena, STR_LIT(TITLE));
    *(DocsBlock **)vec_push(&page->blocks) = link_paragraph(
        arena,
        STR_LIT("Calls documented in SYSCALL.DOC, by INT 21h function number (AH). The numbers "
                "come from the EQUs in DOSSYM.ASM of the same release. Calls that already "
                "existed in MS-DOS 1.x (00h-2Eh) are not described in this document; see the "
                "interrupt list."),
        STR_LIT(""));
    DocsBlock *list = docs_block_new(arena, DOCS_BLOCK_LIST);
    for (size_t i = 0; i < calls->count; i++) {
        const Call *call = vec_at(calls, i);
        DocsBlock *item = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
        Str number = call->has_number ? str_format(arena, "AH=%02Xh", call->number)
                                      : STR_LIT("INT 21h");
        add_span(&item->spans, number, DOCS_FORMAT_CODE, STR_LIT(""));
        add_span(&item->spans, STR_LIT("  "), DOCS_FORMAT_PLAIN, STR_LIT(""));
        add_span(&item->spans, call->name, DOCS_FORMAT_PLAIN, call->id);
        add_span(&item->spans, str_format(arena, " - %.*s", STR_PRINT(call->summary)),
                 DOCS_FORMAT_PLAIN, STR_LIT(""));
        *(Vec **)vec_push(&list->items) = one_block_item(arena, item);
    }
    *(DocsBlock **)vec_push(&page->blocks) = list;
    DocsBlock *heading = docs_block_new(arena, DOCS_BLOCK_HEADING);
    heading->level = 2;
    heading->id = STR_LIT("intro");
    add_span(&heading->spans, STR_LIT("Introduction (SYSCALL.DOC)"), DOCS_FORMAT_PLAIN,
             STR_LIT(""));
    *(DocsBlock **)vec_push(&page->blocks) = heading;
    for (size_t i = 0; i < introduction->count; i++) {
        *(DocsBlock **)vec_push(&page->blocks) = text_block(arena, *(Str *)vec_at(introduction, i));
    }
    return page;
}

static DocsSourcePage *document_page(Arena *arena, size_t index, const Vec *chunks) {
    const char *file = DOCUMENTS[index][0];
    Str title = str_from_cstr(DOCUMENTS[index][2]);
    Str id = str_format(arena, "dos/%s", DOCUMENTS[index][1]);
    DocsSourcePage *page = docs_source_page_new(arena, id, str_from_cstr(LIBRARY), title,
                                                STR_LIT("chapter"));
    page->parent = STR_LIT("dos/index");
    Str stem = str_slice(str_from_cstr(file), 0, strcspn(file, "."));
    add_keyword(arena, page, "!%.*s", str_lower(arena, stem));
    *(DocsBlock **)vec_push(&page->blocks) = title_block(arena, title);
    *(DocsBlock **)vec_push(&page->blocks) = link_paragraph(
        arena, str_format(arena, "%s from the MS-DOS 2.0 source release.", file), STR_LIT(""));
    for (size_t i = 0; i < chunks->count; i++) {
        *(DocsBlock **)vec_push(&page->blocks) = text_block(arena, *(Str *)vec_at(chunks, i));
    }
    return page;
}

static DocsSourcePage *index_page(Arena *arena) {
    static const char TITLE[] = "MS-DOS 2.0 technical documentation";
    DocsSourcePage *page = docs_source_page_new(arena, STR_LIT("dos/index"),
                                                str_from_cstr(LIBRARY), STR_LIT(TITLE),
                                                STR_LIT("index"));
    static const char *const KEYWORDS[] = { "!ms-dos", "@msdos", "@dos" };
    for (size_t i = 0; i < 3; i++) {
        *(Str *)vec_push(&page->keywords) = str_from_cstr(KEYWORDS[i]);
    }
    *(DocsBlock **)vec_push(&page->blocks) = title_block(arena, STR_LIT(TITLE));
    DocsBlock *about = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    add_span(&about->spans,
             STR_LIT("Documents shipped with the MS-DOS 2.0 source code that Microsoft released "
                     "under the MIT license. For every INT 21h function (including the 1.x ones) "
                     "and the BIOS interrupts see "),
             DOCS_FORMAT_PLAIN, STR_LIT(""));
    add_span(&about->spans, STR_LIT("the x86/MS-DOS interrupt list"), DOCS_FORMAT_PLAIN,
             STR_LIT("dosint/index"));
    add_span(&about->spans, STR_LIT("."), DOCS_FORMAT_PLAIN, STR_LIT(""));
    *(DocsBlock **)vec_push(&page->blocks) = about;
    DocsBlock *list = docs_block_new(arena, DOCS_BLOCK_LIST);
    *(Vec **)vec_push(&list->items) = one_block_item(
        arena, link_paragraph(arena, STR_LIT("System Calls Reference (SYSCALL.DOC)"),
                              STR_LIT("dos/syscall")));
    for (size_t i = 0; i < DOCUMENT_COUNT; i++) {
        Str text = str_format(arena, "%s (%s)", DOCUMENTS[i][2], DOCUMENTS[i][0]);
        Str link = str_format(arena, "dos/%s", DOCUMENTS[i][1]);
        *(Vec **)vec_push(&list->items) = one_block_item(arena, link_paragraph(arena, text, link));
    }
    *(DocsBlock **)vec_push(&page->blocks) = list;
    return page;
}

bool docs_msdos_import(Arena *arena, Str path, [[maybe_unused]] Str version, Vec *pages,
                       Error *error) {
    Str dossym;
    Str syscall;
    if (!read_file(arena, path, "v2.0/source/DOSSYM.ASM", &dossym, error)
        || !read_file(arena, path, "v2.0/bin/SYSCALL.DOC", &syscall, error)) {
        return false;
    }
    Map numbers = syscall_numbers(arena, dossym);
    vec_init(pages, arena, sizeof(DocsSourcePage *));
    Vec calls;
    vec_init(&calls, arena, sizeof(Call));
    Vec introduction;
    vec_init(&introduction, arena, sizeof(Str));
    Vec chunks = document_pages(arena, syscall);
    for (size_t i = 0; i < chunks.count; i++) {
        Str chunk = *(Str *)vec_at(&chunks, i);
        Call call;
        if (!read_call_header(arena, chunk, &call.name, &call.summary)) {
            *(Str *)vec_push(&introduction) = chunk;
            continue;
        }
        Str equ = equ_of(arena, &numbers, call.name, true);
        call.has_number = equ.length > 0;
        call.number = call.has_number ? *(int *)map_get(&numbers, equ) : 0;
        call.id = str_format(arena, "dos/syscall/%.*s", STR_PRINT(call.name));
        call.order = calls.count;
        *(DocsSourcePage **)vec_push(pages) = call_page(arena, &numbers, chunk, &call);
        *(Call *)vec_push(&calls) = call;
    }
    *(DocsSourcePage **)vec_push(pages) = calls_chapter(arena, &calls, &introduction);
    for (size_t i = 0; i < DOCUMENT_COUNT; i++) {
        Str text;
        Str name = str_format(arena, "v2.0/bin/%s", DOCUMENTS[i][0]);
        if (!read_file(arena, path, str_to_cstr(arena, name), &text, error)) {
            return false;
        }
        Vec document = document_pages(arena, text);
        *(DocsSourcePage **)vec_push(pages) = document_page(arena, i, &document);
    }
    *(DocsSourcePage **)vec_push(pages) = index_page(arena);
    return true;
}
