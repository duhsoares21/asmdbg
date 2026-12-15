/*
 * dos/srcmap.c — the address <-> source line map of DOS programs. See srcmap.h.
 */
#include "dos/srcmap.h"

#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ scanning text */

/* Whitespace as the listing and map regular expressions of the Python side see it. */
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

/* ------------------------------------------------------------------ the listing */

/* Characters of the listing's data column: hex bytes, and the marks NASM puts around
   relocated values ([...], (...)) and repeated ones (<...>), and ? for unknown bytes. */
static bool is_listing_data(char c) {
    return is_hex_digit(c) || c == '?' || c == '(' || c == ')' || c == '[' || c == ']'
           || c == '<' || c == '>';
}

/* One listing row: "  line  offset(8 hex digits)  data[-]  source". */
static bool parse_listing_row(Str row, DosListingLine *parsed) {
    Scanner scanner = { row, 0 };
    skip_blanks(&scanner);
    size_t start = scanner.at;
    long long line = 0;
    while (!at_end(&scanner) && peek(&scanner) >= '0' && peek(&scanner) <= '9') {
        line = line * 10 + (peek(&scanner) - '0');
        scanner.at += 1;
    }
    if (scanner.at == start || !skip_blanks(&scanner)) {
        return false;
    }
    uint64_t offset;
    size_t digits;
    if (!scan_hex(&scanner, &offset, &digits) || digits != 8 || !skip_blanks(&scanner)) {
        return false;
    }
    size_t data_start = scanner.at;
    size_t hex_digits = 0;
    bool unknown = false;
    while (!at_end(&scanner) && is_listing_data(peek(&scanner))) {
        hex_digits += is_hex_digit(peek(&scanner));
        unknown |= peek(&scanner) == '?';
        scanner.at += 1;
    }
    if (scanner.at == data_start) {
        return false;
    }
    if (peek(&scanner) == '-') {                /* the data goes on in the next row */
        scanner.at += 1;
    }
    if (at_end(&scanner) || !is_blank(peek(&scanner))) {
        return false;
    }
    *parsed = (DosListingLine){ (int)line, offset, unknown ? 0 : hex_digits / 2 };
    return true;
}

Vec dos_srcmap_parse_listing(Arena *arena, Str text) {
    Vec lines;
    vec_init(&lines, arena, sizeof(DosListingLine));
    Map index;                                  /* line number -> index + 1 */
    map_init(&index, arena);
    LineReader reader = { text, 0 };
    Str row;
    while (next_line(&reader, &row)) {
        DosListingLine parsed;
        if (!parse_listing_row(row, &parsed)) {
            continue;
        }
        char key[16];
        int key_length = snprintf(key, sizeof key, "%d", parsed.line);
        Str key_text = { key, (size_t)key_length };
        uintptr_t found = (uintptr_t)map_get(&index, key_text);
        if (found == 0) {
            *(DosListingLine *)vec_push(&lines) = parsed;
            map_put(&index, str_copy(arena, key_text), (void *)(uintptr_t)lines.count);
            continue;
        }
        /* A row that continues the line's bytes adds to its size. */
        DosListingLine *first = vec_at(&lines, found - 1);
        if (first->offset + first->size == parsed.offset && parsed.offset != first->offset) {
            first->size += parsed.size;
        }
    }
    return lines;
}

/* ------------------------------------------------------------------ the NASM map */

static void put_entry(Arena *arena, Vec *entries, Map *index, Str name, uint64_t value) {
    uintptr_t found = (uintptr_t)map_get(index, name);
    if (found != 0) {
        ((DosMapEntry *)vec_at(entries, found - 1))->value = value;
        return;
    }
    Str copy = str_copy(arena, name);
    *(DosMapEntry *)vec_push(entries) = (DosMapEntry){ copy, value };
    map_put(index, copy, (void *)(uintptr_t)entries->count);
}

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
    vec_init(&parsed.sections, arena, sizeof(DosMapEntry));
    vec_init(&parsed.symbols, arena, sizeof(DosMapEntry));
    Map section_index;
    Map symbol_index;
    map_init(&section_index, arena);
    map_init(&symbol_index, arena);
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
            put_entry(arena, &parsed.sections, &section_index, name, value);
        } else if (str_equal(part, STR_LIT("symbols")) && parse_symbol_row(row, &name, &value)) {
            put_entry(arena, &parsed.symbols, &symbol_index, name, value);
        }
    }
    return parsed;
}

/* ------------------------------------------------------------------ the map */

void dos_srcmap_init(DosSourceMap *map, Arena *arena) {
    *map = (DosSourceMap){ .arena = arena };
    vec_init(&map->lines, arena, sizeof(DosSourceLine));
    vec_init(&map->bases, arena, sizeof(DosSectionBase));
    vec_init(&map->symbols, arena, sizeof(DosMapEntry));
    map_init(&map->symbol_index, arena);
}

void dos_srcmap_add_line(DosSourceMap *map, const DosSourceLine *line) {
    DosSourceLine *copy = vec_push(&map->lines);
    *copy = *line;
    copy->section = str_copy(map->arena, line->section);
    copy->file = str_copy(map->arena, line->file);
    copy->text = str_copy(map->arena, line->text);
}

static DosSectionBase *find_base(const DosSourceMap *map, int unit, Str section) {
    for (size_t i = 0; i < map->bases.count; i++) {
        DosSectionBase *base = vec_at(&map->bases, i);
        if (base->unit == unit && str_equal(base->section, section)) {
            return base;
        }
    }
    return nullptr;
}

void dos_srcmap_set_base(DosSourceMap *map, int unit, Str section, uint64_t address) {
    DosSectionBase *base = find_base(map, unit, section);
    if (base == nullptr) {
        base = vec_push(&map->bases);
        *base = (DosSectionBase){ unit, str_copy(map->arena, section), 0 };
    }
    base->address = address;
}

void dos_srcmap_set_symbol(DosSourceMap *map, Str name, uint64_t address) {
    put_entry(map->arena, &map->symbols, &map->symbol_index, name, address);
}

void dos_srcmap_set_symbol_default(DosSourceMap *map, Str name, uint64_t address) {
    if (map_get(&map->symbol_index, name) == nullptr) {
        dos_srcmap_set_symbol(map, name, address);
    }
}

void dos_srcmap_set_com_layout(DosSourceMap *map, const DosNasmMap *nasm_map, uint16_t segment) {
    uint64_t base = (uint64_t)segment << 4;
    for (size_t i = 0; i < nasm_map->sections.count; i++) {
        const DosMapEntry *section = vec_at(&nasm_map->sections, i);
        dos_srcmap_set_base(map, 0, section->name, base + section->value);
    }
    for (size_t i = 0; i < nasm_map->symbols.count; i++) {
        const DosMapEntry *symbol = vec_at(&nasm_map->symbols, i);
        dos_srcmap_set_symbol(map, symbol->name, base + symbol->value);
    }
}

void dos_srcmap_set_exe_layout(DosSourceMap *map, const DosOmfLink *link,
                               uint16_t load_segment) {
    uint64_t base = (uint64_t)load_segment << 4;
    for (size_t i = 0; i < link->contributions.count; i++) {
        const DosOmfContribution *contribution = vec_at(&link->contributions, i);
        dos_srcmap_set_base(map, contribution->module, contribution->segment,
                            base + contribution->linear);
    }
    for (size_t i = 0; i < link->publics.count; i++) {
        const DosOmfSymbol *symbol = vec_at(&link->publics, i);
        dos_srcmap_set_symbol(map, symbol->name,
                              base + (symbol->frame << 4) + (uint64_t)symbol->offset);
    }
}

bool dos_srcmap_address(const DosSourceMap *map, const DosSourceLine *line, uint64_t *address) {
    const DosSectionBase *base = find_base(map, line->unit, line->section);
    if (base == nullptr) {
        return false;
    }
    *address = base->address + line->offset;
    return true;
}

void dos_srcmap_reindex(DosSourceMap *map) {
    size_t capacity = map->lines.count + 1;
    map->sorted_addresses = arena_alloc(map->arena, capacity * sizeof(uint64_t));
    map->sorted_lines = arena_alloc(map->arena, capacity * sizeof(DosSourceLine *));
    map->sorted_count = 0;
    /* Insertion sort by address: stable, so lines at one address keep their order. */
    for (size_t i = 0; i < map->lines.count; i++) {
        const DosSourceLine *line = vec_at(&map->lines, i);
        uint64_t address;
        if (!dos_srcmap_address(map, line, &address)) {
            continue;
        }
        size_t j = map->sorted_count;
        while (j > 0 && map->sorted_addresses[j - 1] > address) {
            map->sorted_addresses[j] = map->sorted_addresses[j - 1];
            map->sorted_lines[j] = map->sorted_lines[j - 1];
            j -= 1;
        }
        map->sorted_addresses[j] = address;
        map->sorted_lines[j] = line;
        map->sorted_count += 1;
    }
}

const DosSourceLine *dos_srcmap_lookup(const DosSourceMap *map, uint64_t address) {
    /* The last line starting at or before `address`. */
    size_t low = 0;
    size_t high = map->sorted_count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        if (map->sorted_addresses[middle] <= address) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (low == 0) {
        return nullptr;
    }
    const DosSourceLine *line = map->sorted_lines[low - 1];
    return address < map->sorted_addresses[low - 1] + line->size ? line : nullptr;
}

static bool same_path(Str a, Str b) {
    if (a.length != b.length) {
        return false;
    }
    for (size_t i = 0; i < a.length; i++) {
        char x = a.data[i] == '/' ? '\\' : a.data[i];
        char y = b.data[i] == '/' ? '\\' : b.data[i];
        if (x >= 'A' && x <= 'Z') {
            x = (char)(x + 32);
        }
        if (y >= 'A' && y <= 'Z') {
            y = (char)(y + 32);
        }
        if (x != y) {
            return false;
        }
    }
    return true;
}

Vec dos_srcmap_addresses_for(Arena *arena, const DosSourceMap *map, Str file, int line) {
    Vec addresses;
    vec_init(&addresses, arena, sizeof(uint64_t));
    for (size_t i = 0; i < map->lines.count; i++) {
        const DosSourceLine *source = vec_at(&map->lines, i);
        uint64_t address;
        if (source->line != line || !same_path(source->file, file)
            || !dos_srcmap_address(map, source, &address)) {
            continue;
        }
        /* Sorted insert, skipping repeats. */
        uint64_t *items = addresses.items;
        size_t at = 0;
        while (at < addresses.count && items[at] < address) {
            at += 1;
        }
        if (at < addresses.count && items[at] == address) {
            continue;
        }
        vec_push(&addresses);
        items = addresses.items;
        memmove(items + at + 1, items + at, (addresses.count - 1 - at) * sizeof *items);
        items[at] = address;
    }
    return addresses;
}

Vec dos_srcmap_lines_of(Arena *arena, const DosSourceMap *map, Str file) {
    Vec lines;
    vec_init(&lines, arena, sizeof(DosLineAddresses));
    for (size_t i = 0; i < map->lines.count; i++) {
        const DosSourceLine *source = vec_at(&map->lines, i);
        uint64_t address;
        if (!same_path(source->file, file) || !dos_srcmap_address(map, source, &address)) {
            continue;
        }
        DosLineAddresses *entry = nullptr;
        for (size_t j = 0; j < lines.count && entry == nullptr; j++) {
            DosLineAddresses *existing = vec_at(&lines, j);
            if (existing->line == source->line) {
                entry = existing;
            }
        }
        if (entry == nullptr) {
            entry = vec_push(&lines);
            entry->line = source->line;
            vec_init(&entry->addresses, arena, sizeof(uint64_t));
        }
        *(uint64_t *)vec_push(&entry->addresses) = address;
    }
    return lines;
}

bool dos_srcmap_symbol_address(const DosSourceMap *map, Str name, uint64_t *address) {
    uintptr_t index = (uintptr_t)map_get(&map->symbol_index, name);
    if (index == 0) {
        return false;
    }
    *address = ((DosMapEntry *)vec_at(&map->symbols, index - 1))->value;
    return true;
}

Str dos_srcmap_symbol_at(const DosSourceMap *map, uint64_t address) {
    Str best_name = STR_LIT("");
    bool found = false;
    uint64_t best = 0;
    for (size_t i = 0; i < map->symbols.count; i++) {
        const DosMapEntry *symbol = vec_at(&map->symbols, i);
        if (symbol->value <= address && (!found || symbol->value > best)
            && !str_starts_with(symbol->name, STR_LIT(".."))) {
            best = symbol->value;
            best_name = symbol->name;
            found = true;
        }
    }
    return best_name;
}

bool dos_srcmap_first_address_in(const DosSourceMap *map, uint64_t start, uint64_t end,
                                 uint64_t *address) {
    for (size_t i = 0; i < map->sorted_count; i++) {
        if (map->sorted_addresses[i] >= start && map->sorted_addresses[i] <= end) {
            *address = map->sorted_addresses[i];
            return true;
        }
    }
    return false;
}
