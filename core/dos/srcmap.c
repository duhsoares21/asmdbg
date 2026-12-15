/*
 * dos/srcmap.c — the NASM map of a .COM and the section layouts of DOS programs. See
 * srcmap.h.
 */
#include "dos/srcmap.h"

#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ scanning text */

/* Whitespace as the map regular expressions of the Python side see it. */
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

typedef struct {
    Str text;
    size_t at;
} Scanner;

static bool at_end(const Scanner *scanner) {
    return scanner->at >= scanner->text.length;
}

static char peek(const Scanner *scanner) {
    return at_end(scanner) ? '\0' : scanner->text.data[scanner->at];
}

/* Skips whitespace; true if there was at least one. */
static bool skip_blanks(Scanner *scanner) {
    size_t start = scanner->at;
    while (!at_end(scanner) && is_blank(peek(scanner))) {
        scanner->at += 1;
    }
    return scanner->at > start;
}

/* A run of hex digits; false when there is none. */
static bool scan_hex(Scanner *scanner, uint64_t *value, size_t *digits) {
    *value = 0;
    size_t start = scanner->at;
    while (!at_end(scanner) && is_hex_digit(peek(scanner))) {
        *value = *value * 16 + (uint64_t)hex_value(peek(scanner));
        scanner->at += 1;
    }
    *digits = scanner->at - start;
    return *digits > 0;
}

/* A run of non-blank characters. */
static Str scan_word(Scanner *scanner) {
    size_t start = scanner->at;
    while (!at_end(scanner) && !is_blank(peek(scanner))) {
        scanner->at += 1;
    }
    return str_slice(scanner->text, start, scanner->at);
}

/* The lines of a text, split at \n, \r\n or \r. */
typedef struct {
    Str text;
    size_t at;
} LineReader;

static bool next_line(LineReader *reader, Str *line) {
    if (reader->at >= reader->text.length) {
        return false;
    }
    size_t start = reader->at;
    size_t end = start;
    while (end < reader->text.length && reader->text.data[end] != '\n'
           && reader->text.data[end] != '\r') {
        end += 1;
    }
    *line = str_slice(reader->text, start, end);
    if (end < reader->text.length && reader->text.data[end] == '\r' && end + 1 < reader->text.length
        && reader->text.data[end + 1] == '\n') {
        end += 1;
    }
    reader->at = end + 1;
    return true;
}

/* ------------------------------------------------------------------ the NASM map */

/* "vstart start stop length progbits|nobits name ..." in the sections part. */
static bool parse_section_row(Str row, Str *name, uint64_t *vstart) {
    Scanner scanner = { row, 0 };
    skip_blanks(&scanner);
    size_t digits;
    uint64_t ignored;
    if (!scan_hex(&scanner, vstart, &digits)) {
        return false;
    }
    for (int column = 0; column < 3; column++) {
        if (!skip_blanks(&scanner) || !scan_hex(&scanner, &ignored, &digits)) {
            return false;
        }
    }
    if (!skip_blanks(&scanner)) {
        return false;
    }
    Str kind = scan_word(&scanner);
    if (!str_equal(kind, STR_LIT("progbits")) && !str_equal(kind, STR_LIT("nobits"))) {
        return false;
    }
    if (!skip_blanks(&scanner)) {
        return false;
    }
    *name = scan_word(&scanner);
    return name->length > 0;
}

/* "real virtual name" in the symbols part, and nothing else on the row. */
static bool parse_symbol_row(Str row, Str *name, uint64_t *address) {
    Scanner scanner = { row, 0 };
    skip_blanks(&scanner);
    size_t digits;
    uint64_t real;
    if (!scan_hex(&scanner, &real, &digits) || !skip_blanks(&scanner)
        || !scan_hex(&scanner, address, &digits) || !skip_blanks(&scanner)) {
        return false;
    }
    *name = scan_word(&scanner);
    skip_blanks(&scanner);
    return name->length > 0 && at_end(&scanner);
}

/* The word after "-- " of a part header, in small letters. */
static Str part_name(Arena *arena, Str header) {
    Str rest = str_slice(header, 3, header.length);
    size_t end = 0;
    while (end < rest.length && rest.data[end] != ' ') {
        end += 1;
    }
    char *lower = arena_alloc(arena, end + 1);
    for (size_t i = 0; i < end; i++) {
        char c = rest.data[i];
        lower[i] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    }
    return (Str){ lower, end };
}

DosNasmMap dos_srcmap_parse_map(Arena *arena, Str text) {
    DosNasmMap parsed;
    nasm_address_list_init(&parsed.sections, arena);
    nasm_address_list_init(&parsed.symbols, arena);
    Str part = STR_LIT("");
    LineReader reader = { text, 0 };
    Str row;
    while (next_line(&reader, &row)) {
        if (str_starts_with(row, STR_LIT("-- "))) {
            part = part_name(arena, row);
            continue;
        }
        Str name;
        uint64_t value;
        if (str_equal(part, STR_LIT("sections")) && parse_section_row(row, &name, &value)) {
            nasm_address_list_put(&parsed.sections, name, value);
        } else if (str_equal(part, STR_LIT("symbols")) && parse_symbol_row(row, &name, &value)) {
            nasm_address_list_put(&parsed.symbols, name, value);
        }
    }
    return parsed;
}

/* ------------------------------------------------------------------ the layouts */

void dos_srcmap_set_com_layout(NasmSourceMap *map, const DosNasmMap *nasm_map, uint16_t segment) {
    uint64_t base = (uint64_t)segment << 4;
    for (size_t i = 0; i < nasm_map->sections.entries.count; i++) {
        const NasmNamedAddress *section = vec_at(&nasm_map->sections.entries, i);
        nasm_srcmap_set_base(map, 0, section->name, base + section->value);
    }
    for (size_t i = 0; i < nasm_map->symbols.entries.count; i++) {
        const NasmNamedAddress *symbol = vec_at(&nasm_map->symbols.entries, i);
        nasm_srcmap_set_symbol(map, symbol->name, base + symbol->value);
    }
}

void dos_srcmap_set_exe_layout(NasmSourceMap *map, const DosOmfLink *link,
                               uint16_t load_segment) {
    uint64_t base = (uint64_t)load_segment << 4;
    for (size_t i = 0; i < link->contributions.count; i++) {
        const DosOmfContribution *contribution = vec_at(&link->contributions, i);
        nasm_srcmap_set_base(map, contribution->module, contribution->segment,
                             base + contribution->linear);
    }
    for (size_t i = 0; i < link->publics.count; i++) {
        const DosOmfSymbol *symbol = vec_at(&link->publics, i);
        nasm_srcmap_set_symbol(map, symbol->name,
                               base + (symbol->frame << 4) + (uint64_t)symbol->offset);
    }
}
