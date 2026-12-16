/*
 * docs/rbil.c — the Interrupt List importer. See rbil.h.
 *
 * Two passes, as in Python: first every entry taken, with its page id (the header code, with
 * "-2", "-3"... when it repeats) and the maps the references need (by interrupt and register,
 * by interrupt alone, by table number); then the pages.
 */
#include "docs/rbil.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "docs/source_page.h"
#include "docs/text.h"
#include "docs/unicode61.h"
#include "docs/zip.h"
#include "dos/cp437.h"

static const char LIBRARY[] = "dosint";
static const char *const PARTS[] = { "inter61a.zip", "inter61b.zip", "inter61c.zip",
                                     "inter61d.zip" };

/* What each interrupt is, for the chapter titles and the index. */
static const char *const INTERRUPT_NAMES[][2] = {
    { "00", "Divide error" },             { "01", "Single step" },
    { "02", "NMI" },                      { "03", "Breakpoint" },
    { "04", "Overflow" },                 { "05", "Print screen / BOUND" },
    { "08", "System timer (IRQ0)" },      { "09", "Keyboard (IRQ1)" },
    { "10", "Video BIOS" },               { "11", "Equipment list" },
    { "12", "Memory size" },              { "13", "Disk BIOS" },
    { "14", "Serial ports" },             { "15", "System services (cassette/AT BIOS)" },
    { "16", "Keyboard BIOS" },            { "17", "Printer BIOS" },
    { "18", "ROM BASIC / boot failure" }, { "19", "Bootstrap loader" },
    { "1A", "Time of day / RTC" },        { "1B", "Ctrl-Break" },
    { "1C", "Timer tick" },               { "1D", "Video parameters" },
    { "1E", "Diskette parameters" },      { "1F", "Graphics font" },
    { "20", "Terminate program" },        { "21", "DOS function calls" },
    { "22", "Terminate address" },        { "23", "Ctrl-C handler" },
    { "24", "Critical error handler" },   { "25", "Absolute disk read" },
    { "26", "Absolute disk write" },      { "27", "Terminate and stay resident" },
    { "28", "DOS idle" },                 { "29", "Fast console output" },
    { "2E", "Pass command to COMMAND" },  { "2F", "Multiplex" },
    { "33", "Mouse driver" },
};

typedef struct {
    Str category;               /* the header's category letter */
    Str interrupt;              /* two hex digits: "21" */
    Str code;                   /* the header's code: "214C", "2F1600" */
    Str head;                   /* the entry's first line: "INT 21 - DOS 2+ - ..." */
    Vec body;                   /* Str: the other lines, tabs expanded, trailing spaces cut */
    Str reg;                    /* "AH=4Ch", the first register line; may be empty */
    Str description;
    Str id;
} Entry;

typedef struct {
    Map by_register;            /* interrupt TAB upper-case register line -> Str * id */
    Map by_interrupt;           /* interrupt -> Str * id */
    Map tables;                 /* table number -> Str * id of the entry that holds it */
} References;

static bool char_at(Str text, size_t at, char c) {
    return at < text.length && text.data[at] == c;
}

static bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
}

static bool is_upper(char c) {
    return c >= 'A' && c <= 'Z';
}

static size_t skip_spaces(Str text, size_t at) {
    size_t length;
    while ((length = docs_text_space_length(text, at)) > 0) {
        at += length;
    }
    return at;
}

static int compare_strs(Str x, Str y) {
    size_t common = x.length < y.length ? x.length : y.length;
    int order = common > 0 ? memcmp(x.data, y.data, common) : 0;
    return order != 0 ? order : (x.length > y.length) - (x.length < y.length);
}

static int compare_str_items(const void *a, const void *b) {
    return compare_strs(*(const Str *)a, *(const Str *)b);
}

static Str *boxed(Arena *arena, Str text) {
    Str *box = arena_alloc(arena, sizeof(Str));
    *box = text;
    return box;
}

/* Puts `key` -> `value` unless the key is there already (dict.setdefault). */
static void put_first(Map *map, Arena *arena, Str key, Str value) {
    if (map_get(map, key) == nullptr) {
        map_put(map, key, boxed(arena, value));
    }
}

static Str map_text(const Map *map, Str key) {
    const Str *value = map_get(map, key);
    return value != nullptr ? *value : STR_LIT("");
}

/* ------------------------------------------------------------------ reading */

/* The INTERRUP.A-R files of the four archives, sorted by name, decoded from CP437. */
static bool read_texts(Arena *arena, Str folder, Vec *texts, Error *error) {
    typedef struct {
        Str name;
        Str text;
    } Named;
    Vec named;
    vec_init(&named, arena, sizeof(Named));
    for (size_t p = 0; p < sizeof PARTS / sizeof PARTS[0]; p++) {
        Str bytes;
        DocsZip zip;
        Str path = file_join(arena, folder, str_from_cstr(PARTS[p]));
        if (!file_read_all(arena, path, &bytes, error)
            || !docs_zip_open(arena, bytes, &zip, error)) {
            return false;
        }
        for (size_t i = 0; i < zip.entries.count; i++) {
            const DocsZipEntry *entry = vec_at(&zip.entries, i);
            Str name = entry->name;
            bool is_part = name.length == 10 && str_starts_with(name, STR_LIT("INTERRUP."))
                           && name.data[9] >= 'A' && name.data[9] <= 'R';
            Str contents;
            if (!is_part) {
                continue;
            }
            if (!docs_zip_read(arena, &zip, entry, &contents, error)) {
                return false;
            }
            *(Named *)vec_push(&named) = (Named){ name, dos_cp437_decode(arena, contents) };
        }
    }
    /* the names are unique, so sorting by name alone is Python's sorted() of the pairs */
    qsort(named.items, named.count, sizeof(Named), compare_str_items);
    vec_init(texts, arena, sizeof(Str));
    for (size_t i = 0; i < named.count; i++) {
        *(Str *)vec_push(texts) = ((Named *)vec_at(&named, i))->text;
    }
    return true;
}

/* An entry header (^--------(.)-([0-9A-F]{2})([0-9A-F-]*?)-*$): after eight dashes, the
   category, '-', the interrupt and a code of hex digits and dashes; the lazy code leaves the
   trailing dashes out. */
static bool read_header(Str line, Str *category, Str *interrupt, Str *code) {
    if (!str_starts_with(line, STR_LIT("--------")) || line.length <= 8) {
        return false;
    }
    size_t after = 8;
    docs_read_utf8(line, &after);
    if (!char_at(line, after, '-') || after + 3 > line.length
        || !is_hex_digit(line.data[after + 1]) || !is_hex_digit(line.data[after + 2])) {
        return false;
    }
    size_t rest = after + 3;
    for (size_t at = rest; at < line.length; at++) {
        if (!is_hex_digit(line.data[at]) && line.data[at] != '-') {
            return false;
        }
    }
    size_t end = line.length;
    while (end > rest && line.data[end - 1] == '-') {
        end -= 1;
    }
    *category = str_slice(line, 8, after);
    *interrupt = str_slice(line, after + 1, after + 3);
    *code = str_slice(line, after + 1, end);     /* the interrupt and the rest, contiguous */
    return true;
}

/* Python's str.expandtabs(8): columns count characters, not bytes. */
static Str expand_tabs(Arena *arena, Str line) {
    StrBuilder out;
    str_builder_init(&out, arena);
    size_t column = 0;
    for (size_t at = 0; at < line.length;) {
        char c = line.data[at];
        if (c == '\t') {
            size_t spaces = 8 - column % 8;
            for (size_t i = 0; i < spaces; i++) {
                str_builder_append_char(&out, ' ');
            }
            column += spaces;
            at += 1;
            continue;
        }
        size_t next = at;
        docs_read_utf8(line, &next);
        str_builder_append(&out, str_slice(line, at, next));
        column = c == '\r' || c == '\n' ? 0 : column + 1;
        at = next;
    }
    return str_builder_result(&out);
}

/* The first register line of the body: "  AH = 4Ch" -> "AH=4Ch"
   (^\s+([A-Z]{2})\s*=\s*([0-9A-F]+h)\b). */
static Str register_line(Arena *arena, const Vec *body) {
    for (size_t i = 0; i < body->count; i++) {
        Str line = *(Str *)vec_at(body, i);
        size_t name = skip_spaces(line, 0);
        if (name == 0 || name + 2 > line.length || !is_upper(line.data[name])
            || !is_upper(line.data[name + 1])) {
            continue;
        }
        size_t equals = skip_spaces(line, name + 2);
        if (!char_at(line, equals, '=')) {
            continue;
        }
        size_t value = skip_spaces(line, equals + 1);
        size_t value_end = value;
        while (value_end < line.length && is_hex_digit(line.data[value_end])) {
            value_end += 1;
        }
        if (value_end == value || !char_at(line, value_end, 'h')
            || (value_end + 1 < line.length && str_is_word_char(line.data[value_end + 1]))) {
            continue;
        }
        return str_format(arena, "%.*s=%.*s", STR_PRINT(str_slice(line, name, name + 2)),
                          STR_PRINT(str_slice(line, value, value_end + 1)));
    }
    return STR_LIT("");
}

static bool is_selected(Str interrupt, Str category) {
    if (category.length != 1) {
        return false;
    }
    char c = category.data[0];
    return c == 'D' || c == 'B' || c == 'C' || (c == 'V' && str_equal(interrupt, STR_LIT("10")))
           || (c == 'M' && str_equal(interrupt, STR_LIT("33")));
}

/* Finishes the entry whose lines were collected: kept when its category is taken and its
   first line is "INT ...". */
static void finish_entry(Arena *arena, Entry *entry, Vec *lines, Vec *entries) {
    if (!is_selected(entry->interrupt, entry->category)) {
        return;
    }
    while (lines->count > 0 && docs_text_is_blank(*(Str *)vec_at(lines, lines->count - 1))) {
        lines->count -= 1;
    }
    if (lines->count == 0 || !str_starts_with(*(Str *)vec_at(lines, 0), STR_LIT("INT "))) {
        return;
    }
    entry->head = docs_text_strip(*(Str *)vec_at(lines, 0));
    vec_init(&entry->body, arena, sizeof(Str));
    for (size_t i = 1; i < lines->count; i++) {
        Str line = expand_tabs(arena, *(Str *)vec_at(lines, i));
        *(Str *)vec_push(&entry->body) = docs_text_rstrip(line);
    }
    entry->reg = register_line(arena, &entry->body);
    entry->description = entry->head;
    for (size_t at = entry->head.length; at-- > 0;) {
        if (str_starts_with(str_slice(entry->head, at, entry->head.length), STR_LIT(" - "))) {
            Str last = str_slice(entry->head, at + 3, entry->head.length);
            entry->description = docs_text_strip(last);
            break;
        }
    }
    *(Entry *)vec_push(entries) = *entry;
}

/* The entries of one file: each header starts one, a "--------!" line ends it. */
static void read_entries(Arena *arena, Str text, Vec *entries) {
    text = docs_text_replace(arena, text, STR_LIT("\r\n"), STR_LIT("\n"));
    Entry current;
    bool has_current = false;
    Vec lines;
    vec_init(&lines, arena, sizeof(Str));
    size_t start = 0;
    for (size_t at = 0; at <= text.length; at++) {
        if (at < text.length && text.data[at] != '\n') {
            continue;
        }
        Str line = str_slice(text, start, at);
        start = at + 1;
        Entry next = { 0 };
        bool is_header = read_header(line, &next.category, &next.interrupt, &next.code);
        if (is_header || str_starts_with(line, STR_LIT("--------!"))) {
            if (has_current) {
                finish_entry(arena, &current, &lines, entries);
            }
            has_current = is_header;
            current = next;
            vec_init(&lines, arena, sizeof(Str));
            continue;
        }
        if (has_current) {
            *(Str *)vec_push(&lines) = line;
        }
    }
    if (has_current) {
        finish_entry(arena, &current, &lines, entries);
    }
}

/* ------------------------------------------------------------------ references */

/* Each "(Table NNNN)" of a line (\(Table (\d{4,5})\)): four or five digits. */
static void find_tables(Str line, Vec *numbers) {
    static const char OPEN[] = "(Table ";
    size_t at = 0;
    size_t found;
    while (str_find(str_slice(line, at, line.length), STR_LIT(OPEN), &found)) {
        size_t digits = at + found + strlen(OPEN);
        size_t end = digits;
        while (end < line.length && line.data[end] >= '0' && line.data[end] <= '9') {
            end += 1;
        }
        if (end - digits >= 4 && end - digits <= 5 && char_at(line, end, ')')) {
            *(Str *)vec_push(numbers) = str_slice(line, digits, end);
            at = end + 1;
        } else {
            at = at + found + 1;
        }
    }
}

/* Each "#NNNN" of a line (#(\d{4,5})): the first four or five digits after a '#'. */
static void find_table_references(Str line, Vec *numbers) {
    size_t at = 0;
    while (at < line.length) {
        if (line.data[at] != '#') {
            at += 1;
            continue;
        }
        size_t end = at + 1;
        while (end < line.length && end - at - 1 < 5 && line.data[end] >= '0'
               && line.data[end] <= '9') {
            end += 1;
        }
        if (end - at - 1 >= 4) {
            *(Str *)vec_push(numbers) = str_slice(line, at + 1, end);
            at = end;
        } else {
            at += 1;
        }
    }
}

static bool contains_str(const Vec *items, Str text) {
    for (size_t i = 0; i < items->count; i++) {
        if (str_equal(*(Str *)vec_at(items, i), text)) {
            return true;
        }
    }
    return false;
}

static Str register_key(Arena *arena, Str interrupt, Str reg) {
    return str_format(arena, "%.*s\t%.*s", STR_PRINT(interrupt), STR_PRINT(str_upper(arena, reg)));
}

/* Ids for every entry and the maps of the references. */
static void index_entries(Arena *arena, Vec *entries, References *references) {
    Map seen;                   /* base id -> int * count */
    map_init(&seen, arena);
    map_init(&references->by_register, arena);
    map_init(&references->by_interrupt, arena);
    map_init(&references->tables, arena);
    for (size_t i = 0; i < entries->count; i++) {
        Entry *entry = vec_at(entries, i);
        Str base = str_format(arena, "%s/%.*s", LIBRARY, STR_PRINT(str_lower(arena, entry->code)));
        int *count = map_get(&seen, base);
        if (count == nullptr) {
            count = arena_alloc(arena, sizeof(int));
            *count = 0;
            map_put(&seen, base, count);
        }
        *count += 1;
        entry->id = *count == 1 ? base : str_format(arena, "%.*s-%d", STR_PRINT(base), *count);
        if (entry->reg.length > 0) {
            put_first(&references->by_register, arena,
                      register_key(arena, entry->interrupt, entry->reg), entry->id);
        }
        put_first(&references->by_interrupt, arena, entry->interrupt, entry->id);
        for (size_t k = 0; k < entry->body.count; k++) {
            Vec numbers;
            vec_init(&numbers, arena, sizeof(Str));
            find_tables(*(Str *)vec_at(&entry->body, k), &numbers);
            for (size_t n = 0; n < numbers.count; n++) {
                put_first(&references->tables, arena, *(Str *)vec_at(&numbers, n), entry->id);
            }
        }
    }
}

/* ------------------------------------------------------------------ pages */

static void add_span(Vec *spans, Str text, DocsFormat format, Str link) {
    *(DocsSpan *)vec_push(spans) = (DocsSpan){ text, format, link };
}

static DocsBlock *title_block(Arena *arena, Str title) {
    DocsBlock *heading = docs_block_new(arena, DOCS_BLOCK_HEADING);
    heading->level = 1;
    add_span(&heading->spans, title, DOCS_FORMAT_PLAIN, STR_LIT(""));
    return heading;
}

static Str interrupt_name(Str interrupt) {
    for (size_t i = 0; i < sizeof INTERRUPT_NAMES / sizeof INTERRUPT_NAMES[0]; i++) {
        if (str_equal(interrupt, str_from_cstr(INTERRUPT_NAMES[i][0]))) {
            return str_from_cstr(INTERRUPT_NAMES[i][1]);
        }
    }
    return STR_LIT("");
}

static Str entry_title(Arena *arena, const Entry *entry) {
    return str_format(arena, "INT %.*sh%s%.*s: %.*s", STR_PRINT(entry->interrupt),
                      entry->reg.length > 0 ? " " : "", STR_PRINT(entry->reg),
                      STR_PRINT(entry->description));
}

/* `text` without its "..." parts (re.sub(r'"[^"]*"', "", text)); a lone '"' stays. */
static Str without_quoted(Arena *arena, Str text) {
    StrBuilder out;
    str_builder_init(&out, arena);
    for (size_t at = 0; at < text.length; at++) {
        size_t close = at + 1;
        while (text.data[at] == '"' && close < text.length && text.data[close] != '"') {
            close += 1;
        }
        if (text.data[at] == '"' && close < text.length) {
            at = close;
            continue;
        }
        str_builder_append_char(&out, text.data[at]);
    }
    return str_builder_result(&out);
}

/* A reference to a table: "#NNNN" or "#NNNN at ..." with four or five digits. */
static bool table_reference(Str reference, Str *number) {
    size_t end = 1;
    while (end < reference.length && reference.data[end] >= '0' && reference.data[end] <= '9') {
        end += 1;
    }
    if (!char_at(reference, 0, '#') || end - 1 < 4 || end - 1 > 5) {
        return false;
    }
    Str rest = str_slice(reference, end, reference.length);
    if (rest.length > 0 && !str_starts_with(rest, STR_LIT(" at "))) {
        return false;
    }
    *number = str_slice(reference, 1, end);
    return true;
}

/* A reference to an entry, matched whole: an optional "INT XX" (and '/'), then register
   lines "AH=4Ch/AL=00h..." ((?:INT ([0-9A-F]{2})/?)?((?:[A-Z]{2}=[0-9A-F]+h/?)*)). Each part
   either matches or the whole reference fails, so no other split is possible. */
static bool entry_reference(Str reference, Str *interrupt, Str *registers) {
    size_t at = 0;
    *interrupt = STR_LIT("");
    if (str_starts_with(reference, STR_LIT("INT ")) && reference.length >= 6
        && is_hex_digit(reference.data[4]) && is_hex_digit(reference.data[5])) {
        *interrupt = str_slice(reference, 4, 6);
        at = char_at(reference, 6, '/') ? 7 : 6;
    }
    size_t first = at;
    while (at + 3 <= reference.length && is_upper(reference.data[at])
           && is_upper(reference.data[at + 1]) && reference.data[at + 2] == '=') {
        size_t end = at + 3;
        while (end < reference.length && is_hex_digit(reference.data[end])) {
            end += 1;
        }
        if (end == at + 3 || !char_at(reference, end, 'h')) {
            break;
        }
        end += 1;
        at = char_at(reference, end, '/') ? end + 1 : end;
    }
    *registers = str_slice(reference, first, reference.length);
    return at == reference.length && (interrupt->length > 0 || registers->length > 0);
}

/* The page a "SeeAlso:" item names; empty when it names none that was taken. */
static Str see_also_target(Arena *arena, Str item, const Entry *entry,
                           const References *references) {
    Str reference = docs_text_strip(without_quoted(arena, item));
    Str number;
    if (table_reference(reference, &number)) {
        return map_text(&references->tables, number);
    }
    Str interrupt;
    Str registers;
    if (!entry_reference(reference, &interrupt, &registers)) {
        return STR_LIT("");
    }
    if (interrupt.length == 0) {
        interrupt = entry->interrupt;
    }
    if (registers.length > 0) {
        size_t slash = 0;
        while (slash < registers.length && registers.data[slash] != '/') {
            slash += 1;
        }
        Str first = str_slice(registers, 0, slash);
        return map_text(&references->by_register, register_key(arena, interrupt, first));
    }
    if (map_get(&references->by_interrupt, interrupt) == nullptr) {
        return STR_LIT("");
    }
    return str_format(arena, "%s/int%.*s", LIBRARY, STR_PRINT(str_lower(arena, interrupt)));
}

/* "SeeAlso: AH=4Ch,INT 2F/AX=1600h,#01234": every item a code span, a link when it names a
   page. */
static DocsBlock *see_also_block(Arena *arena, Str line, const Entry *entry,
                                 const References *references) {
    DocsBlock *paragraph = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    add_span(&paragraph->spans, STR_LIT("SeeAlso: "), DOCS_FORMAT_BOLD, STR_LIT(""));
    size_t colon = 0;
    while (line.data[colon] != ':') {
        colon += 1;
    }
    Str list = str_slice(line, colon + 1, line.length);
    size_t count = 0;
    size_t start = 0;
    for (size_t at = 0; at <= list.length; at++) {
        if (at < list.length && list.data[at] != ',') {
            continue;
        }
        Str item = docs_text_strip(str_slice(list, start, at));
        start = at + 1;
        if (item.length == 0) {
            continue;
        }
        if (count++ > 0) {
            add_span(&paragraph->spans, STR_LIT(", "), DOCS_FORMAT_PLAIN, STR_LIT(""));
        }
        Str target = see_also_target(arena, item, entry, references);
        add_span(&paragraph->spans, item, DOCS_FORMAT_CODE, target);
    }
    return paragraph;
}

/* The collected lines as one preformatted block, without the blank lines at the end. */
static void flush_lines(Arena *arena, Vec *lines, Vec *blocks) {
    while (lines->count > 0 && docs_text_is_blank(*(Str *)vec_at(lines, lines->count - 1))) {
        lines->count -= 1;
    }
    if (lines->count > 0) {
        StrBuilder text;
        str_builder_init(&text, arena);
        for (size_t i = 0; i < lines->count; i++) {
            if (i > 0) {
                str_builder_append_char(&text, '\n');
            }
            str_builder_append(&text, *(Str *)vec_at(lines, i));
        }
        DocsBlock *code = docs_block_new(arena, DOCS_BLOCK_CODE);
        code->language = STR_LIT("text");
        code->text = str_builder_result(&text);
        *(DocsBlock **)vec_push(blocks) = code;
    }
    lines->count = 0;
}

static DocsSourcePage *entry_page(Arena *arena, const Entry *entry,
                                  const References *references) {
    Str title = entry_title(arena, entry);
    DocsSourcePage *page = docs_source_page_new(arena, entry->id, str_from_cstr(LIBRARY), title,
                                                STR_LIT("interrupt"));
    page->signature = entry->head;
    Str lower_interrupt = str_lower(arena, entry->interrupt);
    page->parent = str_format(arena, "%s/int%.*s", LIBRARY, STR_PRINT(lower_interrupt));
    Vec *blocks = &page->blocks;
    *(DocsBlock **)vec_push(blocks) = title_block(arena, title);
    DocsBlock *head = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    add_span(&head->spans, entry->head, DOCS_FORMAT_BOLD, STR_LIT(""));
    *(DocsBlock **)vec_push(blocks) = head;

    Vec own;                    /* Str: tables this entry holds */
    vec_init(&own, arena, sizeof(Str));
    for (size_t i = 0; i < entry->body.count; i++) {
        find_tables(*(Str *)vec_at(&entry->body, i), &own);
    }
    Vec others;                 /* Str: tables of other entries it mentions, in order */
    vec_init(&others, arena, sizeof(Str));
    Vec lines;
    vec_init(&lines, arena, sizeof(Str));
    for (size_t i = 0; i < entry->body.count; i++) {
        Str line = *(Str *)vec_at(&entry->body, i);
        if (str_starts_with(line, STR_LIT("SeeAlso:"))) {
            flush_lines(arena, &lines, blocks);
            *(DocsBlock **)vec_push(blocks) = see_also_block(arena, line, entry, references);
            continue;
        }
        Vec numbers;
        vec_init(&numbers, arena, sizeof(Str));
        find_table_references(line, &numbers);
        for (size_t n = 0; n < numbers.count; n++) {
            Str number = *(Str *)vec_at(&numbers, n);
            if (!contains_str(&own, number) && map_get(&references->tables, number) != nullptr
                && !contains_str(&others, number)) {
                *(Str *)vec_push(&others) = number;
            }
        }
        if (lines.count == 0 && docs_text_is_blank(line)) {
            continue;
        }
        *(Str *)vec_push(&lines) = line;
    }
    flush_lines(arena, &lines, blocks);
    if (others.count > 0) {
        DocsBlock *paragraph = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
        add_span(&paragraph->spans, STR_LIT("Tables in other entries: "), DOCS_FORMAT_BOLD,
                 STR_LIT(""));
        for (size_t n = 0; n < others.count; n++) {
            Str number = *(Str *)vec_at(&others, n);
            if (n > 0) {
                add_span(&paragraph->spans, STR_LIT(", "), DOCS_FORMAT_PLAIN, STR_LIT(""));
            }
            add_span(&paragraph->spans, str_format(arena, "#%.*s", STR_PRINT(number)),
                     DOCS_FORMAT_CODE, map_text(&references->tables, number));
        }
        *(DocsBlock **)vec_push(blocks) = paragraph;
    }

    Vec *keywords = &page->keywords;
    *(Str *)vec_push(keywords) = str_format(arena, "@int %.*sh", STR_PRINT(lower_interrupt));
    if (entry->reg.length > 0) {
        Str reg = str_lower(arena, entry->reg);
        *(Str *)vec_push(keywords) =
            str_format(arena, "!int %.*sh/%.*s", STR_PRINT(lower_interrupt), STR_PRINT(reg));
        *(Str *)vec_push(keywords) = str_format(arena, "@%.*s", STR_PRINT(reg));
    }
    return page;
}

/* The program or version an entry belongs to: the head's second " - " part, when it has at
   least three. */
static Str entry_owner(Str head) {
    size_t cuts[2];
    size_t count = 0;
    for (size_t at = 0; at + 3 <= head.length;) {
        if (str_starts_with(str_slice(head, at, head.length), STR_LIT(" - "))) {
            if (count < 2) {
                cuts[count] = at;
            }
            count += 1;
            at += 3;
        } else {
            at += 1;
        }
    }
    if (count < 2) {
        return STR_LIT("");
    }
    return str_slice(head, cuts[0] + 3, cuts[1]);
}

static int compare_entries(const void *a, const void *b) {
    const Entry *x = *(const Entry *const *)a;
    const Entry *y = *(const Entry *const *)b;
    int order = compare_strs(x->code, y->code);
    return order != 0 ? order : compare_strs(x->id, y->id);
}

/* The chapter of one interrupt: its entries as a list (not a table: the documentation pane
   is narrow, and columns broke words). */
static DocsSourcePage *interrupt_page(Arena *arena, Str interrupt, Vec *members) {
    Str name = interrupt_name(interrupt);
    Str title = name.length > 0
                    ? str_format(arena, "INT %.*sh - %.*s", STR_PRINT(interrupt), STR_PRINT(name))
                    : str_format(arena, "INT %.*sh", STR_PRINT(interrupt));
    Str low = str_lower(arena, interrupt);
    DocsSourcePage *page = docs_source_page_new(
        arena, str_format(arena, "%s/int%.*s", LIBRARY, STR_PRINT(low)), str_from_cstr(LIBRARY),
        title, STR_LIT("chapter"));
    page->parent = str_format(arena, "%s/index", LIBRARY);
    *(Str *)vec_push(&page->keywords) = str_format(arena, "!int %.*sh", STR_PRINT(low));
    *(Str *)vec_push(&page->keywords) = str_format(arena, "!%.*sh", STR_PRINT(low));
    *(Str *)vec_push(&page->keywords) = str_format(arena, "@int %.*s", STR_PRINT(low));
    *(Str *)vec_push(&page->keywords) = str_format(arena, "@int %.*sh", STR_PRINT(low));
    *(DocsBlock **)vec_push(&page->blocks) = title_block(arena, title);
    qsort(members->items, members->count, sizeof(Entry *), compare_entries);
    DocsBlock *list = docs_block_new(arena, DOCS_BLOCK_LIST);
    for (size_t i = 0; i < members->count; i++) {
        const Entry *entry = *(Entry **)vec_at(members, i);
        DocsBlock *item = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
        if (entry->reg.length > 0) {
            add_span(&item->spans, entry->reg, DOCS_FORMAT_CODE, STR_LIT(""));
            add_span(&item->spans, STR_LIT("  "), DOCS_FORMAT_PLAIN, STR_LIT(""));
        }
        add_span(&item->spans, entry->description, DOCS_FORMAT_PLAIN, entry->id);
        Str owner = entry_owner(entry->head);
        if (owner.length > 0) {
            add_span(&item->spans, str_format(arena, "  (%.*s)", STR_PRINT(owner)),
                     DOCS_FORMAT_PLAIN, STR_LIT(""));
        }
        Vec *blocks = arena_alloc(arena, sizeof(Vec));
        vec_init(blocks, arena, sizeof(DocsBlock *));
        *(DocsBlock **)vec_push(blocks) = item;
        *(Vec **)vec_push(&list->items) = blocks;
    }
    *(DocsBlock **)vec_push(&page->blocks) = list;
    return page;
}

static DocsSourcePage *index_page(Arena *arena, const Map *groups) {
    DocsSourcePage *page = docs_source_page_new(
        arena, str_format(arena, "%s/index", LIBRARY), str_from_cstr(LIBRARY),
        STR_LIT("x86/MS-DOS interrupts (Ralf Brown's Interrupt List)"), STR_LIT("index"));
    static const char *const KEYWORDS[] = { "!interrupts", "@interrupt list", "@rbil" };
    for (size_t i = 0; i < 3; i++) {
        *(Str *)vec_push(&page->keywords) = str_from_cstr(KEYWORDS[i]);
    }
    *(DocsBlock **)vec_push(&page->blocks) = title_block(arena, STR_LIT("x86/MS-DOS interrupts"));
    DocsBlock *about = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
    add_span(&about->spans,
             STR_LIT("From Ralf Brown's Interrupt List, release 61 (16 Jul 2000). Only the core "
                     "entries are here: DOS kernel, BIOS, CPU-generated, video BIOS (INT 10h) and "
                     "mouse driver (INT 33h); entries of third-party programs are left out. The "
                     "text of each entry is unchanged."),
             DOCS_FORMAT_PLAIN, STR_LIT(""));
    *(DocsBlock **)vec_push(&page->blocks) = about;
    Vec interrupts;
    vec_init(&interrupts, arena, sizeof(Str));
    for (size_t i = 0; i < groups->entries.count; i++) {
        *(Str *)vec_push(&interrupts) = ((MapEntry *)vec_at(&groups->entries, i))->key;
    }
    qsort(interrupts.items, interrupts.count, sizeof(Str), compare_str_items);
    DocsBlock *list = docs_block_new(arena, DOCS_BLOCK_LIST);
    for (size_t i = 0; i < interrupts.count; i++) {
        Str interrupt = *(Str *)vec_at(&interrupts, i);
        size_t count = ((Vec *)map_get(groups, interrupt))->count;
        Str name = interrupt_name(interrupt);
        DocsBlock *item = docs_block_new(arena, DOCS_BLOCK_PARAGRAPH);
        Str link = str_format(arena, "%s/int%.*s", LIBRARY,
                              STR_PRINT(str_lower(arena, interrupt)));
        add_span(&item->spans, str_format(arena, "INT %.*sh", STR_PRINT(interrupt)),
                 DOCS_FORMAT_CODE, link);
        Str label = str_format(arena, "%s%.*s (%zu %s)", name.length > 0 ? " - " : "",
                               STR_PRINT(name), count, count == 1 ? "entry" : "entries");
        add_span(&item->spans, label, DOCS_FORMAT_PLAIN, STR_LIT(""));
        Vec *blocks = arena_alloc(arena, sizeof(Vec));
        vec_init(blocks, arena, sizeof(DocsBlock *));
        *(DocsBlock **)vec_push(blocks) = item;
        *(Vec **)vec_push(&list->items) = blocks;
    }
    *(DocsBlock **)vec_push(&page->blocks) = list;
    return page;
}

bool docs_rbil_import(Arena *arena, Str path, [[maybe_unused]] Str version, Vec *pages,
                      Error *error) {
    Vec texts;
    if (!read_texts(arena, path, &texts, error)) {
        return false;
    }
    Vec entries;
    vec_init(&entries, arena, sizeof(Entry));
    for (size_t i = 0; i < texts.count; i++) {
        read_entries(arena, *(Str *)vec_at(&texts, i), &entries);
    }
    References references;
    index_entries(arena, &entries, &references);

    vec_init(pages, arena, sizeof(DocsSourcePage *));
    Map groups;                 /* interrupt -> Vec of Entry *, in order of first appearance */
    map_init(&groups, arena);
    for (size_t i = 0; i < entries.count; i++) {
        Entry *entry = vec_at(&entries, i);
        *(DocsSourcePage **)vec_push(pages) = entry_page(arena, entry, &references);
        Vec *members = map_get(&groups, entry->interrupt);
        if (members == nullptr) {
            members = arena_alloc(arena, sizeof(Vec));
            vec_init(members, arena, sizeof(Entry *));
            map_put(&groups, entry->interrupt, members);
        }
        *(Entry **)vec_push(members) = entry;
    }
    for (size_t i = 0; i < groups.entries.count; i++) {
        const MapEntry *group = vec_at(&groups.entries, i);
        *(DocsSourcePage **)vec_push(pages) = interrupt_page(arena, group->key, group->value);
    }
    *(DocsSourcePage **)vec_push(pages) = index_page(arena, &groups);
    return true;
}
