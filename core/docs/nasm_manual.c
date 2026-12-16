/*
 * docs/nasm_manual.c — the NASM manual importer. See nasm_manual.h.
 *
 * The manual's HTML is regular (it is generated), so nasm.py read its structure with regular
 * expressions: headings <hN id="...">, <code> terms in titles, the index's term/ref pairs.
 * Each expression became a scanning function here, named after what it found; where the
 * expression could backtrack in a way that changes the result (the "<code>A</code> and
 * <code>B</code>:" titles), the function tries the same alternatives in the same order.
 * The body of each page goes through docs/html_blocks, with hooks for links, headings and
 * the language of code blocks.
 */
#include "docs/nasm_manual.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "docs/html.h"
#include "docs/html_blocks.h"
#include "docs/source_page.h"
#include "docs/text.h"
#include "docs/zip.h"

static const char LIBRARY[] = "nasm";

/* ------------------------------------------------------------------ scanning */

static size_t find_from(Str text, size_t at, const char *needle) {
    size_t found;
    if (at > text.length) {
        return SIZE_MAX;
    }
    return str_find(str_slice(text, at, text.length), str_from_cstr(needle), &found) ? at + found
                                                                                  : SIZE_MAX;
}

static bool starts_at(Str text, size_t at, const char *prefix) {
    size_t length = strlen(prefix);
    return at + length <= text.length && memcmp(text.data + at, prefix, length) == 0;
}

static size_t skip_spaces(Str text, size_t at) {
    size_t length;
    while (at < text.length && (length = docs_text_space_length(text, at)) > 0) {
        at += length;
    }
    return at;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_upper_or_digit(char c) {
    return is_digit(c) || (c >= 'A' && c <= 'Z');
}

/* The text of HTML without its tags and with references replaced (nasm.py's _strip_tags). */
static Str plain_text(Arena *arena, Str html) {
    return docs_html_unescape(arena, docs_text_strip_tags(arena, html));
}

typedef struct {
    size_t start;               /* the '<' of <hN */
    size_t end;                 /* after </hN> */
    int level;                  /* 2, 3 or 4 */
    Str id;
    Str raw;                    /* the HTML between the tags */
} Heading;

/* The next <hN id="...">...</hN> (N from 2 to 4) at or after `from`. */
static bool find_heading(Str text, size_t from, Heading *heading) {
    for (size_t p = from; (p = find_from(text, p, "<h")) != SIZE_MAX; p++) {
        if (p + 2 >= text.length || text.data[p + 2] < '2' || text.data[p + 2] > '4'
            || !starts_at(text, p + 3, " id=\"")) {
            continue;
        }
        size_t id_start = p + 8;
        size_t id_end = id_start;
        while (id_end < text.length && text.data[id_end] != '"') {
            id_end += 1;
        }
        if (id_end == id_start || !starts_at(text, id_end, "\">")) {
            continue;
        }
        char close[] = "</h0>";
        close[3] = text.data[p + 2];
        size_t content = id_end + 2;
        size_t closing = find_from(text, content, close);
        if (closing == SIZE_MAX) {
            continue;
        }
        *heading = (Heading){
            .start = p, .end = closing + 5, .level = text.data[p + 2] - '0',
            .id = str_slice(text, id_start, id_end), .raw = str_slice(text, content, closing),
        };
        return true;
    }
    return false;
}

/* The text of every <code>...</code> in `html`, plain and trimmed (nasm.py's _codes). */
static Vec code_texts(Arena *arena, Str html) {
    Vec codes;
    vec_init(&codes, arena, sizeof(Str));
    size_t at = 0;
    size_t open;
    while ((open = find_from(html, at, "<code>")) != SIZE_MAX) {
        size_t close = find_from(html, open + 6, "</code>");
        if (close == SIZE_MAX) {
            break;
        }
        Str inner = str_slice(html, open + 6, close);
        *(Str *)vec_push(&codes) = docs_text_strip(plain_text(arena, inner));
        at = close + 7;
    }
    return codes;
}

/* "5.6.\u2002Title" -> number "5.6" and the rest, from `at` (nasm.py's _NUM without the
   optional "Chapter"/"Appendix"). False when the text does not start with a number. */
static bool split_number(Str text, size_t at, Str *number, Str *rest) {
    size_t p = skip_spaces(text, at);
    size_t begin = p;
    while (p < text.length && is_upper_or_digit(text.data[p])) {
        p += 1;
    }
    if (p == begin) {
        return false;
    }
    while (p + 1 < text.length && text.data[p] == '.' && is_digit(text.data[p + 1])) {
        p += 1;
        while (p < text.length && is_digit(text.data[p])) {
            p += 1;
        }
    }
    if (p >= text.length || (text.data[p] != '.' && text.data[p] != ':')) {
        return false;
    }
    size_t after = skip_spaces(text, p + 1);
    if (after == p + 1) {
        return false;
    }
    *number = str_slice(text, begin, p);
    *rest = str_slice(text, after, text.length);
    return true;
}

/* A heading's text as number and title: '5.6.&ensp;Multi-Line Macros: <code>%macro</code>'
   -> "5.6", "Multi-Line Macros: %macro" (nasm.py's _split_title). */
static void split_title(Arena *arena, Str raw, Str *number, Str *title) {
    Str text = docs_text_strip(plain_text(arena, raw));
    Str rest;
    bool found = false;
    if (str_starts_with(text, STR_LIT("Chapter"))) {
        found = split_number(text, 7, number, &rest);
    } else if (str_starts_with(text, STR_LIT("Appendix"))) {
        found = split_number(text, 8, number, &rest);
    }
    if (!found) {
        found = split_number(text, 0, number, &rest);
    }
    if (!found) {
        *number = STR_LIT("");
        *title = docs_text_replace_spaces(arena, text, STR_LIT(" "));
        return;
    }
    *title = docs_text_strip(docs_text_replace_spaces(arena, rest, STR_LIT(" ")));
}

/* The search forms of a code term: '%macro' -> "%macro"; '[WARNING]' -> "[warning]",
   "warning" (nasm.py's _term_forms). */
static Vec term_forms(Arena *arena, Str code) {
    Vec forms;
    vec_init(&forms, arena, sizeof(Str));
    Str lowered = str_lower(arena, docs_text_strip(code));
    if (lowered.length > 0) {
        *(Str *)vec_push(&forms) = lowered;
    }
    size_t begin = 0;
    size_t end = lowered.length;
    while (begin < end && (lowered.data[begin] == '[' || lowered.data[begin] == ']')) {
        begin += 1;
    }
    while (end > begin && (lowered.data[end - 1] == '[' || lowered.data[end - 1] == ']')) {
        end -= 1;
    }
    Str inner = docs_text_strip(str_slice(lowered, begin, end));
    if (inner.length > 0 && !str_equal(inner, lowered)) {
        *(Str *)vec_push(&forms) = inner;
    }
    return forms;
}

/* After "</code>": a separator between two terms (",", "and", "or", "&amp;") with the spaces
   around it; where it ends, or SIZE_MAX. */
static size_t separator_end(Str text, size_t at) {
    size_t p = skip_spaces(text, at);
    static const char *const SEPARATORS[] = { ",", "and", "or", "&amp;" };
    for (size_t i = 0; i < 4; i++) {
        if (starts_at(text, p, SEPARATORS[i])) {
            return skip_spaces(text, p + strlen(SEPARATORS[i]));
        }
    }
    return SIZE_MAX;
}

/* A title that starts with the terms it defines, "<code>STRUC</code> and <code>ENDSTRUC</code>:
   ...": where that leading part ends (at the ':'), or SIZE_MAX. This is nasm.py's _LEAD,
   ^((?:<code>.*?</code>(?:\s*(?:,|and|or|&amp;)\s*)?)+):, with its backtracking: a term may
   run past a "</code>" when that is the only way to reach the ':'. */
static size_t leading_terms_end(Str text, size_t at) {
    if (!starts_at(text, at, "<code>")) {
        return SIZE_MAX;
    }
    for (size_t search = at + 6;; ) {
        size_t close = find_from(text, search, "</code>");
        if (close == SIZE_MAX) {
            return SIZE_MAX;
        }
        size_t after = close + 7;
        size_t candidates[2] = { separator_end(text, after), after };
        for (size_t i = 0; i < 2; i++) {
            size_t next = candidates[i];
            if (next == SIZE_MAX) {
                continue;
            }
            if (next < text.length && text.data[next] == ':') {
                return next;
            }
            size_t deeper = leading_terms_end(text, next);
            if (deeper != SIZE_MAX) {
                return deeper;
            }
        }
        search = close + 1;
    }
}

/* The part of a raw heading after its number: what follows the first "&ensp;". */
static Str after_number(Str raw) {
    size_t found;
    return str_find(raw, STR_LIT("&ensp;"), &found) ? str_slice(raw, found + 6, raw.length) : raw;
}

static bool contains_str(const Vec *list, Str text) {
    for (size_t i = 0; i < list->count; i++) {
        if (str_equal(*(Str *)vec_at(list, i), text)) {
            return true;
        }
    }
    return false;
}

/* The code terms of a heading as keywords, '!' for the ones the title defines, each pointing
   at `anchor` when there is one (nasm.py's _heading_terms). */
static void add_heading_terms(Arena *arena, Vec *keywords, Str raw, Str anchor) {
    Str after = docs_text_strip(after_number(raw));
    size_t lead_end = leading_terms_end(after, 0);
    Vec lead;
    vec_init(&lead, arena, sizeof(Str));
    if (lead_end != SIZE_MAX) {
        lead = code_texts(arena, str_slice(after, 0, lead_end));
    }
    Vec codes = code_texts(arena, raw);
    for (size_t i = 0; i < codes.count; i++) {
        Str code = *(Str *)vec_at(&codes, i);
        Vec forms = term_forms(arena, code);
        for (size_t k = 0; k < forms.count; k++) {
            Str form = *(Str *)vec_at(&forms, k);
            *(Str *)vec_push(keywords) = str_format(arena, "%s%.*s%s%.*s",
                                                    contains_str(&lead, code) ? "!" : "",
                                                    STR_PRINT(form), anchor.length > 0 ? "#" : "",
                                                    STR_PRINT(anchor));
        }
    }
}

/* The program a shell example starts with (nasm.py's _code_lang, first test). */
static bool starts_with_command(Str line) {
    static const char *const COMMANDS[] = {
        "nasm", "ndisasm", "ld", "gcc", "cc", "tlink", "link", "alink", "make", "./configure",
        "djlink",
    };
    for (size_t i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; i++) {
        size_t length = strlen(COMMANDS[i]);
        if (starts_at(line, 0, COMMANDS[i]) && str_is_word_boundary(line, length)) {
            return true;
        }
    }
    return false;
}

/* \b(int|void|char|struct)\s+\**\w+\s*\( somewhere in the text: a C function declaration. */
static bool has_c_function(Str text) {
    static const char *const TYPES[] = { "int", "void", "char", "struct" };
    for (size_t at = 0; at < text.length; at++) {
        if (!str_is_word_boundary(text, at)) {
            continue;
        }
        for (size_t i = 0; i < 4; i++) {
            if (!starts_at(text, at, TYPES[i])) {
                continue;
            }
            size_t p = at + strlen(TYPES[i]);
            size_t spaced = skip_spaces(text, p);
            if (spaced == p) {
                continue;
            }
            p = spaced;
            while (p < text.length && text.data[p] == '*') {
                p += 1;
            }
            size_t word = p;
            while (p < text.length && str_is_word_char(text.data[p])) {
                p += 1;
            }
            if (p == word) {
                continue;
            }
            p = skip_spaces(text, p);
            if (p < text.length && text.data[p] == '(') {
                return true;
            }
        }
    }
    return false;
}

/* The instruction a line of appendix F starts with: "MOVSD", "VCVTPS2PH", "ADDPS.X" (nasm.py's
   _INSN); empty when it starts with none. */
static Str instruction_name(Str line) {
    if (line.length == 0 || line.data[0] < 'A' || line.data[0] > 'Z') {
        return STR_LIT("");
    }
    size_t p = 1;
    while (p < line.length && is_upper_or_digit(line.data[p])) {
        p += 1;
    }
    if (p + 1 < line.length && line.data[p] == '.' && is_upper_or_digit(line.data[p + 1])) {
        size_t q = p + 1;
        while (q < line.length && is_upper_or_digit(line.data[q])) {
            q += 1;
        }
        if (str_is_word_boundary(line, q)) {
            return str_slice(line, 0, q);
        }
    }
    return str_is_word_boundary(line, p) ? str_slice(line, 0, p) : STR_LIT("");
}

/* ------------------------------------------------------------------ the manual */

typedef struct {
    Str page_id;
    int level;
    Str id;
    Str number;
    Str title;
    Str raw;
    size_t start;
} Segment;

typedef struct {
    Str file;
    Str body;
    Vec segments;               /* Segment */
} Chapter;

typedef struct {
    Arena *arena;
    Map *files;                 /* file name -> Str * HTML */
    Map anchor_page;            /* heading id -> Str * page id (empty: none) */
    Map file_page;              /* file name -> Str * chapter page id */
} Manual;

static Str *new_str(Arena *arena, Str text) {
    Str *stored = arena_alloc(arena, sizeof(Str));
    *stored = text;
    return stored;
}

static Str lookup(const Map *map, Str key) {
    Str *found = map_get(map, key);
    return found != nullptr ? *found : STR_LIT("");
}

/* The part of a page between <div class="contents and the last </div>. */
static Str contents_of(Str html) {
    size_t begin;
    if (!str_find(html, STR_LIT("<div class=\"contents"), &begin)) {
        return STR_LIT("");
    }
    size_t end = SIZE_MAX;
    for (size_t at = html.length; at >= 6; at--) {
        if (memcmp(html.data + at - 6, "</div>", 6) == 0) {
            end = at - 6;
            break;
        }
    }
    if (end == SIZE_MAX) {
        end = html.length - 1;      /* Python's text[i:-1] */
    }
    return end > begin ? str_slice(html, begin, end) : STR_LIT("");
}

/* nasm01.html .. nasm99.html and nasmaa.html .. nasmaz.html, but not the contents (nasm00). */
static bool is_chapter_file(Str name) {
    if (name.length != 11 || !str_starts_with(name, STR_LIT("nasm"))
        || !str_ends_with(name, STR_LIT(".html")) || str_equal(name, STR_LIT("nasm00.html"))) {
        return false;
    }
    char a = name.data[4];
    char b = name.data[5];
    return (is_digit(a) && is_digit(b)) || (a == 'a' && b >= 'a' && b <= 'z');
}

static bool splits_page(Str file, int level) {
    return level <= 3 || (level == 4 && str_equal(file, STR_LIT("nasmaf.html")));
}

static int compare_names(const void *a, const void *b) {
    Str x = *(const Str *)a;
    Str y = *(const Str *)b;
    size_t common = x.length < y.length ? x.length : y.length;
    int order = common > 0 ? memcmp(x.data, y.data, common) : 0;
    return order != 0 ? order : (x.length > y.length) - (x.length < y.length);
}

/* First pass: which headings start a page, and which page every anchor belongs to. */
static Vec find_chapters(Manual *manual) {
    Arena *arena = manual->arena;
    Vec names;
    vec_init(&names, arena, sizeof(Str));
    for (size_t i = 0; i < manual->files->entries.count; i++) {
        *(Str *)vec_push(&names) = ((MapEntry *)vec_at(&manual->files->entries, i))->key;
    }
    qsort(names.items, names.count, sizeof(Str), compare_names);

    Vec chapters;
    vec_init(&chapters, arena, sizeof(Chapter));
    for (size_t i = 0; i < names.count; i++) {
        Str file = *(Str *)vec_at(&names, i);
        if (!is_chapter_file(file)) {
            continue;
        }
        Str body = contents_of(lookup(manual->files, file));
        Chapter chapter = { .file = file, .body = body };
        vec_init(&chapter.segments, arena, sizeof(Segment));
        Str current = STR_LIT("");
        bool has_heading = false;
        Heading heading;
        for (size_t at = 0; find_heading(body, at, &heading); at = heading.end) {
            has_heading = true;
            if (splits_page(file, heading.level)) {
                Segment *segment = vec_push(&chapter.segments);
                split_title(arena, heading.raw, &segment->number, &segment->title);
                Str own = segment->number.length > 0 ? segment->number : heading.id;
                segment->page_id = str_format(arena, "%s/%.*s", LIBRARY, STR_PRINT(own));
                segment->level = heading.level;
                segment->id = heading.id;
                segment->raw = heading.raw;
                segment->start = heading.start;
                current = segment->page_id;
                if (heading.level == 2) {
                    map_put(&manual->file_page, file, new_str(arena, current));
                }
            }
            map_put(&manual->anchor_page, heading.id, new_str(arena, current));
        }
        if (has_heading) {
            *(Chapter *)vec_push(&chapters) = chapter;
        }
    }
    return chapters;
}

static bool is_web_address(Str href) {
    static const char *const SCHEMES[] = { "http://", "https://", "ftp://", "news:", "mailto:" };
    for (size_t i = 0; i < 5; i++) {
        if (str_starts_with(href, str_from_cstr(SCHEMES[i]))) {
            return true;
        }
    }
    return false;
}

/* An href of `file` as a page of the model: "nasm/5.6", "nasm/5.6#section-5.6.1", the root
   "nasm", the web address itself, or empty when it leads nowhere known (nasm.py's link). */
static Str manual_link(const Manual *manual, Str file, Str href) {
    if (is_web_address(href)) {
        return href;
    }
    Str target = href;
    Str anchor = STR_LIT("");
    size_t hash;
    if (str_find(href, STR_LIT("#"), &hash)) {
        target = str_slice(href, 0, hash);
        anchor = str_slice(href, hash + 1, href.length);
    }
    if (target.length == 0) {
        target = file;
    }
    if (!str_ends_with(target, STR_LIT(".html"))) {
        return STR_LIT("");
    }
    if (str_equal(target, STR_LIT("nasm00.html"))) {
        return str_from_cstr(LIBRARY);
    }
    if (anchor.length == 0) {
        return lookup(&manual->file_page, target);
    }
    Str page = lookup(&manual->anchor_page, anchor);
    if (page.length == 0) {
        return lookup(&manual->file_page, target);
    }
    size_t slash;
    Str own = str_find(page, STR_LIT("/"), &slash) ? str_slice(page, slash + 1, page.length) : page;
    Arena *arena = manual->arena;
    if (str_equal(anchor, str_format(arena, "section-%.*s", STR_PRINT(own)))
        || str_equal(anchor, str_format(arena, "chapter-%.*s", STR_PRINT(own)))
        || str_equal(anchor, str_format(arena, "appendix-%.*s", STR_PRINT(own)))) {
        return page;
    }
    return str_format(arena, "%.*s#%.*s", STR_PRINT(page), STR_PRINT(anchor));
}

/* ------------------------------------------------------------------ pages */

typedef struct {
    const Manual *manual;
    Str file;
    DocsSourcePage *page;
    bool is_appendix_f;
} PageContext;

/* Appendix F lists instructions in plain text; elsewhere a block is a shell command, C or NASM. */
static Str code_language(void *context, Str text) {
    const PageContext *page = context;
    if (page->is_appendix_f) {
        return STR_LIT("text");
    }
    Str first = docs_text_lstrip(text);
    size_t newline;
    if (str_find(first, STR_LIT("\n"), &newline)) {
        first = str_slice(first, 0, newline);
    }
    if (starts_with_command(first)) {
        return STR_LIT("shell");
    }
    size_t found;
    if (str_find(text, STR_LIT("#include"), &found)
        || (has_c_function(text) && str_find(text, STR_LIT("{"), &found))) {
        return STR_LIT("c");
    }
    return STR_LIT("nasm");
}

static Str link_hook(void *context, [[maybe_unused]] Arena *arena, Str href) {
    const PageContext *page = context;
    return manual_link(page->manual, page->file, href);
}

/* Inner headings: h4/h5 become levels 2/3, lose the dot after their number, and give their
   anchor a title for search results. */
static DocsBlock *heading_hook(void *context, Arena *arena, int level, Str id, Vec spans) {
    PageContext *page = context;
    Str number;
    Str title;
    split_title(arena, docs_spans_text(arena, &spans), &number, &title);
    Str anchor_title = docs_text_strip(str_format(arena, "%.*s %.*s", STR_PRINT(number),
                                                  STR_PRINT(title)));
    docs_source_page_set_anchor(page->page, arena, id, anchor_title);

    DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_HEADING);
    block->level = level - 2 < 2 ? 2 : level - 2 > 3 ? 3 : level - 2;
    block->id = id;
    vec_init(&block->spans, arena, sizeof(DocsSpan));
    for (size_t i = 0; i < spans.count; i++) {
        *(DocsSpan *)vec_push(&block->spans) = *(DocsSpan *)vec_at(&spans, i);
    }
    if (number.length > 0 && block->spans.count > 0) {
        DocsSpan *first = vec_at(&block->spans, 0);
        Str ignored_number;
        Str rest;
        if (split_number(first->text, 0, &ignored_number, &rest)) {
            first->text = str_format(arena, "%.*s %.*s", STR_PRINT(number), STR_PRINT(rest));
        }
    }
    return block;
}

/* The spans of a page title, keeping its <code> parts as code (nasm.py's _title_spans). */
static Vec title_spans(Arena *arena, Str raw, Str prefix) {
    Vec spans;
    vec_init(&spans, arena, sizeof(DocsSpan));
    if (prefix.length > 0) {
        *(DocsSpan *)vec_push(&spans) = (DocsSpan){ prefix, DOCS_FORMAT_PLAIN, STR_LIT("") };
    }
    Str text = after_number(raw);
    size_t at = 0;
    while (at <= text.length) {
        size_t open = find_from(text, at, "<code>");
        size_t close = open != SIZE_MAX ? find_from(text, open + 6, "</code>") : SIZE_MAX;
        size_t part_end = close != SIZE_MAX ? open : text.length;
        Str part = str_slice(text, at, part_end);
        Str plain = docs_text_replace_spaces(arena, plain_text(arena, part), STR_LIT(" "));
        if (plain.length > 0) {
            *(DocsSpan *)vec_push(&spans) = (DocsSpan){ plain, DOCS_FORMAT_PLAIN, STR_LIT("") };
        }
        if (close == SIZE_MAX) {
            break;
        }
        Str code = plain_text(arena, str_slice(text, open, close + 7));
        *(DocsSpan *)vec_push(&spans) = (DocsSpan){ code, DOCS_FORMAT_CODE, STR_LIT("") };
        at = close + 7;
    }
    return spans;
}

static DocsBlock *heading_block(Arena *arena, int level, Str id, Vec spans) {
    DocsBlock *block = docs_block_new(arena, DOCS_BLOCK_HEADING);
    block->level = level;
    block->id = id;
    block->spans = spans;
    return block;
}

/* A list item that is one paragraph with one linked span. */
static void add_link_item(Arena *arena, DocsBlock *list, Str text, Str target) {
    DocsBlock *paragraph = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    *(DocsSpan *)vec_push(&paragraph->spans) = (DocsSpan){ text, DOCS_FORMAT_PLAIN, target };
    Vec *item = arena_alloc(arena, sizeof(Vec));
    vec_init(item, arena, sizeof(DocsBlock *));
    *(DocsBlock **)vec_push(item) = paragraph;
    *(Vec **)vec_push(&list->items) = item;
}

static Str parent_of(const Segment *segment, Str chapter_page) {
    if (segment->level == 2) {
        return str_from_cstr(LIBRARY);
    }
    if (segment->level == 3) {
        return chapter_page;
    }
    Str id = segment->page_id;
    for (size_t at = id.length; at > 0; at--) {
        if (id.data[at - 1] == '.') {
            return str_slice(id, 0, at - 1);
        }
    }
    return id;
}

static void add_instruction_terms(Arena *arena, DocsSourcePage *page, const Vec *blocks) {
    for (size_t i = 0; i < blocks->count; i++) {
        const DocsBlock *block = *(DocsBlock **)vec_at(blocks, i);
        if (block->kind != DOCS_BLOCK_CODE) {
            continue;
        }
        size_t begin = 0;
        for (size_t at = 0; at <= block->text.length; at++) {
            if (at == block->text.length || block->text.data[at] == '\n') {
                Str name = instruction_name(str_slice(block->text, begin, at));
                if (name.length > 0) {
                    *(Str *)vec_push(&page->keywords) = str_lower(arena, name);
                }
                begin = at + 1;
            }
        }
    }
}

static DocsSourcePage *convert_segment(Manual *manual, const Chapter *chapter, size_t index) {
    Arena *arena = manual->arena;
    const Segment *segment = vec_at(&chapter->segments, index);
    size_t end = index + 1 < chapter->segments.count
                     ? ((Segment *)vec_at(&chapter->segments, index + 1))->start
                     : chapter->body.length;
    Str chunk = str_slice(chapter->body, segment->start, end);
    /* The page's own heading becomes its h1 below; the body starts after "</hN>". Python's
       find(">", -1) looked from the last character when there was no "</h". */
    size_t heading_close = find_from(chunk, 0, "</h");
    if (heading_close == SIZE_MAX) {
        heading_close = chunk.length > 0 ? chunk.length - 1 : 0;
    }
    size_t tag_close = find_from(chunk, heading_close, ">");
    chunk = str_slice(chunk, tag_close == SIZE_MAX ? 0 : tag_close + 1, chunk.length);

    Str chapter_page = ((Segment *)vec_at(&chapter->segments, 0))->page_id;
    Str full_title;
    if (segment->level == 2) {
        Str plain = plain_text(arena, segment->raw);
        Str spaced = docs_text_replace(arena, plain, STR_LIT("\u2002"), STR_LIT(" "));
        full_title = docs_text_strip(spaced);
    } else {
        full_title = docs_text_strip(str_format(arena, "%.*s %.*s", STR_PRINT(segment->number),
                                                STR_PRINT(segment->title)));
    }
    Str kind = segment->level == 2 ? STR_LIT("chapter") : STR_LIT("section");
    DocsSourcePage *page = docs_source_page_new(arena, segment->page_id, str_from_cstr(LIBRARY),
                                                full_title, kind);
    page->parent = parent_of(segment, chapter_page);

    PageContext context = {
        .manual = manual, .file = chapter->file, .page = page,
        .is_appendix_f = str_equal(chapter->file, STR_LIT("nasmaf.html")),
    };
    DocsHtmlBlocksHooks hooks = {
        .context = &context, .link = link_hook, .heading = heading_hook,
        .code_language = code_language,
    };
    Vec blocks = docs_html_blocks(arena, chunk, &hooks);

    Str prefix = STR_LIT("");
    if (segment->level == 2) {
        size_t colon;
        Str head = str_find(full_title, STR_LIT(":"), &colon) ? str_slice(full_title, 0, colon)
                                                               : full_title;
        prefix = str_format(arena, "%.*s: ", STR_PRINT(head));
    } else if (segment->number.length > 0) {
        prefix = str_format(arena, "%.*s ", STR_PRINT(segment->number));
    }
    Vec title = title_spans(arena, segment->raw, prefix);
    *(DocsBlock **)vec_push(&page->blocks) = heading_block(arena, 1, segment->id, title);
    for (size_t i = 0; i < blocks.count; i++) {
        *(DocsBlock **)vec_push(&page->blocks) = *(DocsBlock **)vec_at(&blocks, i);
    }

    add_heading_terms(arena, &page->keywords, segment->raw, STR_LIT(""));
    Heading inner;
    for (size_t at = 0; find_heading(chunk, at, &inner); at = inner.end) {
        add_heading_terms(arena, &page->keywords, inner.raw, inner.id);
    }
    if (context.is_appendix_f) {
        add_instruction_terms(arena, page, &blocks);
    }
    return page;
}

/* The manual's index: each term with its references becomes '@' keywords on the pages it
   points to, plus its text as '~' free text (nasm.py, end of convert_files). */
static void add_index_terms(Manual *manual, Map *pages) {
    Arena *arena = manual->arena;
    Str index = lookup(manual->files, STR_LIT("nasmix.html"));
    static const char TERM[] = "<div class=\"term\">";
    static const char REF[] = "<div class=\"ref\">";
    size_t at = 0;
    size_t term;
    while ((term = find_from(index, at, TERM)) != SIZE_MAX) {
        size_t term_text = skip_spaces(index, term + strlen(TERM));
        size_t term_close = SIZE_MAX;
        size_t ref_text = 0;
        size_t ref_close = SIZE_MAX;
        size_t search = term_text;
        while ((term_close = find_from(index, search, "</div>")) != SIZE_MAX) {
            size_t p = skip_spaces(index, term_close + 6);
            if (starts_at(index, p, REF)) {
                ref_text = skip_spaces(index, p + strlen(REF));
                ref_close = find_from(index, ref_text, "</div>");
                if (ref_close != SIZE_MAX) {
                    break;
                }
            }
            search = term_close + 1;
        }
        if (term_close == SIZE_MAX || ref_close == SIZE_MAX) {
            at = term + 1;
            continue;
        }
        Str term_html = docs_text_rstrip(str_slice(index, term_text, term_close));
        Str refs = docs_text_rstrip(str_slice(index, ref_text, ref_close));
        at = ref_close + 6;

        Vec codes = code_texts(arena, term_html);
        Str plain = docs_text_strip(
            docs_text_replace_spaces(arena, plain_text(arena, term_html), STR_LIT(" ")));
        size_t href_at = 0;
        size_t href;
        while ((href = find_from(refs, href_at, "href=\"")) != SIZE_MAX) {
            size_t value = href + 6;
            size_t quote = value;
            while (quote < refs.length && refs.data[quote] != '"') {
                quote += 1;
            }
            if (quote == value || quote >= refs.length) {
                href_at = href + 1;
                continue;
            }
            href_at = quote + 1;
            Str target = manual_link(manual, STR_LIT("nasmix.html"), str_slice(refs, value, quote));
            if (target.length == 0 || str_starts_with(target, STR_LIT("http"))
                || str_starts_with(target, STR_LIT("ftp"))
                || str_starts_with(target, STR_LIT("news"))) {
                continue;
            }
            Str page_id = target;
            Str anchor = STR_LIT("");
            size_t hash;
            if (str_find(target, STR_LIT("#"), &hash)) {
                page_id = str_slice(target, 0, hash);
                anchor = str_slice(target, hash + 1, target.length);
            }
            DocsSourcePage *page = map_get(pages, page_id);
            if (page == nullptr) {
                continue;
            }
            for (size_t i = 0; i < codes.count; i++) {
                Vec forms = term_forms(arena, *(Str *)vec_at(&codes, i));
                for (size_t k = 0; k < forms.count; k++) {
                    Str form = *(Str *)vec_at(&forms, k);
                    *(Str *)vec_push(&page->keywords) =
                        anchor.length > 0
                            ? str_format(arena, "@%.*s#%.*s", STR_PRINT(form), STR_PRINT(anchor))
                            : str_format(arena, "@%.*s", STR_PRINT(form));
                }
            }
            if (plain.length > 0) {
                *(Str *)vec_push(&page->keywords) = str_format(arena, "~%.*s", STR_PRINT(plain));
            }
        }
    }
}

static Vec convert_manual(Arena *arena, Map *files, Str version) {
    Manual manual = { .arena = arena, .files = files };
    map_init(&manual.anchor_page, arena);
    map_init(&manual.file_page, arena);
    Vec chapters = find_chapters(&manual);

    Map pages;                  /* page id -> DocsSourcePage *, in the order of the Python dict */
    map_init(&pages, arena);
    Str root_title = docs_text_strip(str_format(arena, "NASM - The Netwide Assembler %.*s",
                                                STR_PRINT(version)));
    Str library = str_from_cstr(LIBRARY);
    DocsSourcePage *root = docs_source_page_new(arena, library, library, root_title,
                                                STR_LIT("index"));
    DocsBlock *root_list = docs_block_new(arena, DOCS_BLOCK_LIST);

    for (size_t c = 0; c < chapters.count; c++) {
        const Chapter *chapter = vec_at(&chapters, c);
        for (size_t s = 0; s < chapter->segments.count; s++) {
            DocsSourcePage *page = convert_segment(&manual, chapter, s);
            map_put(&pages, page->id, page);
        }
        Str chapter_id = ((Segment *)vec_at(&chapter->segments, 0))->page_id;
        DocsSourcePage *chapter_page = map_get(&pages, chapter_id);
        DocsBlock *sections = docs_block_new(arena, DOCS_BLOCK_LIST);
        for (size_t s = 1; s < chapter->segments.count; s++) {
            const Segment *segment = vec_at(&chapter->segments, s);
            DocsSourcePage *section = map_get(&pages, segment->page_id);
            if (str_equal(section->parent, chapter_id)) {
                add_link_item(arena, sections, section->title, section->id);
            }
        }
        if (sections->items.count > 0) {
            *(DocsBlock **)vec_push(&chapter_page->blocks) = sections;
        }
        add_link_item(arena, root_list, chapter_page->title, chapter_id);
    }

    Vec title;
    vec_init(&title, arena, sizeof(DocsSpan));
    *(DocsSpan *)vec_push(&title) = (DocsSpan){ root_title, DOCS_FORMAT_PLAIN, STR_LIT("") };
    *(DocsBlock **)vec_push(&root->blocks) = heading_block(arena, 1, STR_LIT(""), title);
    *(DocsBlock **)vec_push(&root->blocks) = root_list;
    map_put(&pages, root->id, root);

    add_index_terms(&manual, &pages);

    Vec result;
    vec_init(&result, arena, sizeof(DocsSourcePage *));
    for (size_t i = 0; i < pages.entries.count; i++) {
        *(DocsSourcePage **)vec_push(&result) = ((MapEntry *)vec_at(&pages.entries, i))->value;
    }
    return result;
}

bool docs_nasm_manual_import(Arena *arena, Str path, Str version, Vec *pages, Error *error) {
    Str bytes;
    DocsZip zip;
    if (!file_read_all(arena, path, &bytes, error) || !docs_zip_open(arena, bytes, &zip, error)) {
        return false;
    }
    Map files;
    map_init(&files, arena);
    for (size_t i = 0; i < zip.entries.count; i++) {
        const DocsZipEntry *entry = vec_at(&zip.entries, i);
        if (!str_starts_with(entry->name, STR_LIT("doc/html/"))
            || !str_ends_with(entry->name, STR_LIT(".html"))) {
            continue;
        }
        Str contents;
        if (!docs_zip_read(arena, &zip, entry, &contents, error)) {
            return false;
        }
        map_put(&files, file_name_of(entry->name), new_str(arena, contents));
    }
    *pages = convert_manual(arena, &files, version);
    return true;
}
