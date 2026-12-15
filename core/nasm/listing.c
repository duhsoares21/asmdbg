/*
 * nasm/listing.c — reading a NASM listing and turning it into source map lines. See
 * listing.h.
 *
 * A listing row is "  line  offset(8 hex digits)  data[-]  source". The data column holds
 * hex bytes, the marks NASM puts around relocated values ([...], (...)) and repeated ones
 * (<...>), and ? for unknown bytes (resb); a final '-' says the data goes on in the next
 * row.
 */
#include "nasm/listing.h"

#include <stdio.h>
#include <stdlib.h>

#include "base/file.h"
#include "base/map.h"
#include "base/process.h"
#include "nasm/text.h"

/* ------------------------------------------------------------------ scanning a row */

/* Whitespace as the listing regular expression of the Python side sees it. */
static bool is_blank(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r') || (c >= 0x1C && c <= 0x1F);
}

static bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    return (c | 0x20) - 'a' + 10;
}

static bool is_listing_data(char c) {
    return is_hex_digit(c) || c == '?' || c == '(' || c == ')' || c == '[' || c == ']'
           || c == '<' || c == '>';
}

typedef struct {
    int line;
    uint64_t offset;
    Str data;                   /* the data column, without the final '-' */
    bool is_unknown;            /* has '?' */
    uint64_t size;              /* bytes in the data column; 0 when unknown */
} ListingRow;

static size_t skip_blanks(Str text, size_t at) {
    while (at < text.length && is_blank(text.data[at])) {
        at += 1;
    }
    return at;
}

static bool parse_row(Str row, ListingRow *parsed) {
    size_t at = skip_blanks(row, 0);
    size_t start = at;
    long long line = 0;
    while (at < row.length && row.data[at] >= '0' && row.data[at] <= '9') {
        line = line * 10 + (row.data[at] - '0');
        at += 1;
    }
    size_t after = skip_blanks(row, at);
    if (at == start || after == at) {
        return false;
    }
    at = after;
    uint64_t offset = 0;
    size_t digits = 0;
    while (at < row.length && is_hex_digit(row.data[at])) {
        offset = offset * 16 + (uint64_t)hex_value(row.data[at]);
        at += 1;
        digits += 1;
    }
    after = skip_blanks(row, at);
    if (digits != 8 || after == at) {
        return false;
    }
    at = after;
    size_t data_start = at;
    size_t hex_digits = 0;
    bool is_unknown = false;
    while (at < row.length && is_listing_data(row.data[at])) {
        hex_digits += is_hex_digit(row.data[at]);
        is_unknown |= row.data[at] == '?';
        at += 1;
    }
    if (at == data_start) {
        return false;
    }
    Str data = str_slice(row, data_start, at);
    if (at < row.length && row.data[at] == '-') {
        at += 1;
    }
    if (at >= row.length || !is_blank(row.data[at])) {
        return false;
    }
    *parsed = (ListingRow){ (int)line, offset, data, is_unknown, is_unknown ? 0 : hex_digits / 2 };
    return true;
}

/* Appends the bytes of a data column, -1 for those inside relocation marks. */
static void append_code(Vec *code, Str data) {
    int depth = 0;
    int digits = 0;
    int value = 0;
    for (size_t i = 0; i < data.length; i++) {
        char c = data.data[i];
        if (c == '[' || c == '(' || c == '<') {
            depth += 1;
        } else if (c == ']' || c == ')' || c == '>') {
            depth -= 1;
        } else {
            value = value * 16 + hex_value(c);
            digits += 1;
            if (digits == 2) {
                *(int16_t *)vec_push(code) = depth != 0 ? (int16_t)-1 : (int16_t)value;
                digits = 0;
                value = 0;
            }
        }
    }
}

/* ------------------------------------------------------------------ the listing */

/* The lines of a text, split at \n, \r\n or \r. */
static bool next_line(Str text, size_t *at, Str *line) {
    if (*at >= text.length) {
        return false;
    }
    size_t start = *at;
    size_t end = start;
    while (end < text.length && text.data[end] != '\n' && text.data[end] != '\r') {
        end += 1;
    }
    *line = str_slice(text, start, end);
    if (end + 1 < text.length && text.data[end] == '\r' && text.data[end + 1] == '\n') {
        end += 1;
    }
    *at = end + 1;
    return true;
}

Vec nasm_listing_parse(Arena *arena, Str text) {
    Vec lines;
    vec_init(&lines, arena, sizeof(NasmListingLine));
    Vec codes;                                  /* Vec of int16_t, one per entry of `lines` */
    vec_init(&codes, arena, sizeof(Vec));
    Map index;                                  /* line number -> index + 1 */
    map_init(&index, arena);
    size_t at = 0;
    Str row;
    while (next_line(text, &at, &row)) {
        ListingRow parsed;
        if (!parse_row(row, &parsed)) {
            continue;
        }
        char key[16];
        int key_length = snprintf(key, sizeof key, "%d", parsed.line);
        Str key_text = { key, (size_t)key_length };
        uintptr_t found = (uintptr_t)map_get(&index, key_text);
        if (found == 0) {
            *(NasmListingLine *)vec_push(&lines) =
                (NasmListingLine){ parsed.line, parsed.offset, parsed.size, nullptr };
            Vec *code = vec_push(&codes);
            vec_init(code, arena, sizeof(int16_t));
            map_put(&index, str_copy(arena, key_text), (void *)(uintptr_t)lines.count);
            found = lines.count;
        } else {
            /* A row that continues the line's bytes adds to its size. */
            NasmListingLine *first = vec_at(&lines, found - 1);
            if (first->offset + first->size == parsed.offset && parsed.offset != first->offset) {
                first->size += parsed.size;
            }
        }
        if (!parsed.is_unknown) {
            append_code(vec_at(&codes, found - 1), parsed.data);
        }
    }
    for (size_t i = 0; i < lines.count; i++) {
        NasmListingLine *line = vec_at(&lines, i);
        const Vec *code = vec_at(&codes, i);
        if (line->size > 0 && code->count == line->size) {
            line->code = code->items;
        }
    }
    return lines;
}

/* ------------------------------------------------------------------ assembling again */

Str nasm_listing_source_text(Arena *arena, const NasmPreprocessed *preprocessed, Str tail) {
    StrBuilder text;
    str_builder_init(&text, arena);
    for (size_t i = 0; i < preprocessed->lines.count; i++) {
        const NasmLine *line = vec_at(&preprocessed->lines, i);
        str_builder_append(&text, line->text);
        str_builder_append_char(&text, '\n');
    }
    str_builder_append(&text, tail);
    return str_builder_result(&text);
}

bool nasm_listing_assemble(Arena *arena, const NasmUnit *unit, Str format, Str source,
                           Str listing, Str output, Error *error) {
    Str arguments[] = { STR_LIT("-f"), format, STR_LIT("-l"), listing, STR_LIT("-o"), output,
                        source };
    ProcessCommand command = {
        .program = unit->nasm,
        .arguments = arguments,
        .argument_count = sizeof arguments / sizeof arguments[0],
        .working_directory = unit->cwd,
    };
    ProcessOutput result;
    if (!process_run(arena, &command, &result, error)) {
        return false;
    }
    if (result.exit_code != 0) {
        error_set(error, "nasm (listagem) falhou: %.*s", STR_PRINT(result.standard_error));
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ lines of the map */

static int compare_listing_lines(const void *a, const void *b) {
    const NasmListingLine *x = a;
    const NasmListingLine *y = b;
    return (x->line > y->line) - (x->line < y->line);
}

void nasm_listing_index(Arena *arena, const NasmSymbolTable *table, Vec listing,
                        NasmUnitListing *indexed) {
    const Vec *lines = &table->preprocessed->lines;
    size_t count = lines->count;
    *indexed = (NasmUnitListing){ .table = table, .listing = listing, .line_count = count };
    qsort(listing.items, listing.count, sizeof(NasmListingLine), compare_listing_lines);
    indexed->by_line = arena_alloc(arena, (count + 2) * sizeof *indexed->by_line);
    indexed->statement_of_line = arena_alloc(arena, (count + 2) * sizeof(int));
    indexed->line_of_statement = arena_alloc(arena, (count + 1) * sizeof(int));
    for (size_t n = 0; n <= count + 1; n++) {
        indexed->by_line[n] = nullptr;
        indexed->statement_of_line[n] = -1;
    }
    int statement = 0;
    for (size_t n = 1; n <= count; n++) {
        const NasmLine *line = vec_at(lines, n - 1);
        if (nasm_trim(line->text).length > 0) {
            indexed->statement_of_line[n] = statement;
            indexed->line_of_statement[statement] = (int)n;
            statement += 1;
        }
    }
    for (size_t i = 0; i < listing.count; i++) {
        const NasmListingLine *entry = vec_at(&listing, i);
        if (entry->line >= 1 && (size_t)entry->line <= count) {
            indexed->by_line[entry->line] = entry;
        }
    }
}

void nasm_listing_add_code_lines(NasmSourceMap *map, int unit, const NasmUnitListing *listing) {
    const NasmSymbolTable *table = listing->table;
    for (size_t i = 0; i < listing->listing.count; i++) {
        const NasmListingLine *entry = vec_at(&listing->listing, i);
        if (entry->line < 1 || (size_t)entry->line > listing->line_count) {
            continue;
        }
        int index = listing->statement_of_line[entry->line];
        if (index < 0 || (size_t)index >= table->statements.count) {
            continue;
        }
        const NasmStatement *statement = vec_at(&table->statements, (size_t)index);
        if (statement->op.kind != NASM_OP_INSTRUCTION || entry->size == 0) {
            continue;
        }
        const NasmPlacement *placement = vec_at(&table->placement, (size_t)index);
        NasmSourceLine line = {
            .unit = unit,
            .statement = index,
            .section = placement->section,
            .offset = entry->offset,
            .size = entry->size,
            .code = entry->code,
            .file = statement->line->site.file,
            .line = statement->line->site.line,
            .text = nasm_trim(statement->line->text),
        };
        nasm_srcmap_add_line(map, &line);
    }
}
