/*
 * tests/dos_srcmap_tool.c — the C source map for tests/test_core_dos_srcmap.py, which asks
 * the Python one the same questions.
 *
 *     dos_srcmap_tool listing FILE      the listing lines: "LINE OFFSET SIZE"
 *     dos_srcmap_tool map FILE          the NASM map: "section NAME VALUE", "symbol NAME VALUE"
 *     dos_srcmap_tool script FILE       runs a script, one command a line (text fields in hex):
 *         line UNIT STATEMENT SECTION OFFSET SIZE FILE LINE TEXT
 *         base UNIT SECTION ADDRESS     symbol NAME ADDRESS     default NAME ADDRESS
 *         com MAPFILE SEGMENT           exe SEGMENT OBJECT...
 *         reindex
 *         lookup ADDRESS                addresses FILE LINE     lines FILE
 *         symbol_at ADDRESS             address NAME            first START END
 *         dump                          (bases and symbols)
 *         program com|exe UNITS         builds the whole map from NASM units (dos/program);
 *                                       UNITS is a JSON file: [{source, cwd, format, defines,
 *                                       include_dirs, nasm}, ...]
 *         maplines                      the map's lines, in the order added
 *         size NAME                     dos_program_symbol_size
 * Numbers are decimal. Answers are one line each (`lines` and `dump`: several).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/arena.h"
#include "base/file.h"
#include "base/json.h"
#include "dos/omf.h"
#include "dos/program.h"
#include "dos/srcmap.h"
#include "nasm/listing.h"

static Str from_hex(Arena *arena, Str hex) {
    if (str_equal(hex, STR_LIT("-"))) {
        return STR_LIT("");
    }
    char *bytes = arena_alloc(arena, hex.length / 2 + 1);
    for (size_t i = 0; i + 1 < hex.length; i += 2) {
        char pair[3] = { hex.data[i], hex.data[i + 1], '\0' };
        bytes[i / 2] = (char)strtol(pair, nullptr, 16);
    }
    return (Str){ bytes, hex.length / 2 };
}

/* The fields of a script line, split at spaces (a \r before the \n counts as one). */
typedef struct {
    Str items[64];
    int count;
} Fields;

static Fields split(Str line) {
    Fields fields = { 0 };
    size_t at = 0;
    while (at < line.length && fields.count < 64) {
        while (at < line.length && (line.data[at] == ' ' || line.data[at] == '\r')) {
            at += 1;
        }
        size_t start = at;
        while (at < line.length && line.data[at] != ' ' && line.data[at] != '\r') {
            at += 1;
        }
        if (at > start) {
            fields.items[fields.count++] = str_slice(line, start, at);
        }
    }
    return fields;
}

static unsigned long long number(Arena *arena, Str text) {
    return strtoull(str_to_cstr(arena, text), nullptr, 10);
}

static bool read_text(Arena *arena, Str path, Str *text) {
    Error error;
    if (!file_read_all(arena, path, text, &error)) {
        printf("erro: %s\n", error.message);
        return false;
    }
    return true;
}

static bool link_objects(Arena *arena, NasmSourceMap *map, const Fields *fields) {
    int count = fields->count - 2;
    DosOmfModule *modules = arena_alloc(arena, (size_t)(count + 1) * sizeof *modules);
    Error error;
    for (int i = 0; i < count; i++) {
        Str path = from_hex(arena, fields->items[2 + i]);
        Str data;
        if (!read_text(arena, path, &data)
            || !dos_omf_read(arena, (const uint8_t *)data.data, data.length, path, &modules[i],
                             &error)) {
            printf("erro: %s\n", error.message);
            return false;
        }
    }
    DosOmfLink link;
    if (!dos_omf_link(arena, modules, count, &link, &error)) {
        printf("erro: %s\n", error.message);
        return false;
    }
    dos_srcmap_set_exe_layout(map, &link, (uint16_t)number(arena, fields->items[1]));
    return true;
}

static void print_lines_of(Arena *arena, const NasmSourceMap *map, Str file) {
    Vec lines = nasm_srcmap_lines_of(arena, map, file);
    printf("lines %zu\n", lines.count);
    for (size_t i = 0; i < lines.count; i++) {
        const NasmLineAddresses *entry = vec_at(&lines, i);
        printf("  %d:", entry->line);
        for (size_t j = 0; j < entry->addresses.count; j++) {
            printf(" %llu", (unsigned long long)*(uint64_t *)vec_at(&entry->addresses, j));
        }
        printf("\n");
    }
}

static void dump(const NasmSourceMap *map) {
    for (size_t i = 0; i < map->bases.count; i++) {
        const NasmSectionBase *base = vec_at(&map->bases, i);
        printf("base %d %.*s %llu\n", base->unit, STR_PRINT(base->section),
               (unsigned long long)base->address);
    }
    for (size_t i = 0; i < map->symbols.entries.count; i++) {
        const NasmNamedAddress *symbol = vec_at(&map->symbols.entries, i);
        printf("symbol %.*s %llu\n", STR_PRINT(symbol->name), (unsigned long long)symbol->value);
    }
}

static DosProgram program;

static Str json_string(const Value *object, const char *key) {
    const Value *value = value_object_get(object, str_from_cstr(key));
    return value != nullptr && value->kind == VALUE_STRING ? value->string : (Str){ 0 };
}

static void json_strings(const Value *object, const char *key, Vec *out) {
    const Value *array = value_object_get(object, str_from_cstr(key));
    for (size_t i = 0; array != nullptr && i < array->items.count; i++) {
        *(Str *)vec_push(out) = value_array_at(array, i)->string;
    }
}

static bool load_program(Arena *arena, NasmSourceMap *map, const Fields *f) {
    Str text;
    Value *list;
    Error error;
    if (!read_text(arena, from_hex(arena, f->items[2]), &text)
        || !json_parse(arena, text, &list, &error)) {
        return false;
    }
    NasmUnit *units = arena_alloc(arena, (list->items.count + 1) * sizeof *units);
    for (size_t i = 0; i < list->items.count; i++) {
        const Value *item = value_array_at(list, i);
        nasm_unit_init(&units[i], arena);
        units[i].source = json_string(item, "source");
        units[i].cwd = json_string(item, "cwd");
        units[i].format = json_string(item, "format");
        units[i].nasm = json_string(item, "nasm");
        json_strings(item, "defines", &units[i].defines);
        json_strings(item, "include_dirs", &units[i].include_dirs);
    }
    bool is_exe = str_equal(f->items[1], STR_LIT("exe"));
    if (!dos_program_load(arena, units, list->items.count, is_exe, &program, &error)) {
        printf("erro: %s\n", error.message);
        return true;
    }
    *map = program.map;
    return true;
}

static void print_map_lines(const NasmSourceMap *map) {
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *line = vec_at(&map->lines, i);
        printf("line %d %d %.*s %llu %llu ", line->unit, line->statement,
               STR_PRINT(line->section), (unsigned long long)line->offset,
               (unsigned long long)line->size);
        for (size_t j = 0; j < line->file.length; j++) {
            char c = line->file.data[j];
            putchar(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
        printf(" %d %.*s\n", line->line, STR_PRINT(line->text));
    }
}

static bool run_command(Arena *arena, NasmSourceMap *map, const Fields *f) {
    Str word = f->items[0];
    if (str_equal(word, STR_LIT("line"))) {
        NasmSourceLine line = {
            .unit = (int)number(arena, f->items[1]),
            .statement = (int)number(arena, f->items[2]),
            .section = from_hex(arena, f->items[3]),
            .offset = number(arena, f->items[4]),
            .size = number(arena, f->items[5]),
            .file = from_hex(arena, f->items[6]),
            .line = (int)number(arena, f->items[7]),
            .text = from_hex(arena, f->items[8]),
        };
        nasm_srcmap_add_line(map, &line);
    } else if (str_equal(word, STR_LIT("base"))) {
        nasm_srcmap_set_base(map, (int)number(arena, f->items[1]), from_hex(arena, f->items[2]),
                            number(arena, f->items[3]));
    } else if (str_equal(word, STR_LIT("symbol"))) {
        nasm_srcmap_set_symbol(map, from_hex(arena, f->items[1]), number(arena, f->items[2]));
    } else if (str_equal(word, STR_LIT("default"))) {
        nasm_srcmap_set_symbol_default(map, from_hex(arena, f->items[1]),
                                      number(arena, f->items[2]));
    } else if (str_equal(word, STR_LIT("com"))) {
        Str text;
        if (!read_text(arena, from_hex(arena, f->items[1]), &text)) {
            return false;
        }
        DosNasmMap nasm_map = dos_srcmap_parse_map(arena, text);
        dos_srcmap_set_com_layout(map, &nasm_map, (uint16_t)number(arena, f->items[2]));
    } else if (str_equal(word, STR_LIT("exe"))) {
        return link_objects(arena, map, f);
    } else if (str_equal(word, STR_LIT("reindex"))) {
        nasm_srcmap_reindex(map);
    } else if (str_equal(word, STR_LIT("lookup"))) {
        const NasmSourceLine *line = nasm_srcmap_lookup(map, number(arena, f->items[1]));
        if (line == nullptr) {
            printf("lookup -\n");
        } else {
            printf("lookup %d %d %d %.*s\n", line->unit, line->statement, line->line,
                   STR_PRINT(line->text));
        }
    } else if (str_equal(word, STR_LIT("addresses"))) {
        Vec addresses = nasm_srcmap_addresses_for(arena, map, from_hex(arena, f->items[1]),
                                                 (int)number(arena, f->items[2]));
        printf("addresses");
        for (size_t i = 0; i < addresses.count; i++) {
            printf(" %llu", (unsigned long long)*(uint64_t *)vec_at(&addresses, i));
        }
        printf("\n");
    } else if (str_equal(word, STR_LIT("lines"))) {
        print_lines_of(arena, map, from_hex(arena, f->items[1]));
    } else if (str_equal(word, STR_LIT("symbol_at"))) {
        Str name = nasm_srcmap_symbol_at(map, number(arena, f->items[1]));
        printf("symbol_at %.*s\n", name.length > 0 ? (int)name.length : 1,
               name.length > 0 ? name.data : "-");
    } else if (str_equal(word, STR_LIT("address"))) {
        uint64_t address;
        if (nasm_srcmap_symbol_address(map, from_hex(arena, f->items[1]), &address)) {
            printf("address %llu\n", (unsigned long long)address);
        } else {
            printf("address -\n");
        }
    } else if (str_equal(word, STR_LIT("first"))) {
        uint64_t address;
        if (nasm_srcmap_first_address_in(map, number(arena, f->items[1]),
                                        number(arena, f->items[2]), &address)) {
            printf("first %llu\n", (unsigned long long)address);
        } else {
            printf("first -\n");
        }
    } else if (str_equal(word, STR_LIT("dump"))) {
        dump(map);
    } else if (str_equal(word, STR_LIT("program"))) {
        return load_program(arena, map, f);
    } else if (str_equal(word, STR_LIT("maplines"))) {
        print_map_lines(map);
    } else if (str_equal(word, STR_LIT("size"))) {
        printf("size %llu\n", (unsigned long long)dos_program_symbol_size(
                                   &program, from_hex(arena, f->items[1])));
    }
    return true;
}

static int run_script(Arena *arena, Str path) {
    Str script;
    if (!read_text(arena, path, &script)) {
        return 1;
    }
    NasmSourceMap map;
    nasm_srcmap_init(&map, arena);
    size_t at = 0;
    while (at < script.length) {
        size_t end = at;
        while (end < script.length && script.data[end] != '\n') {
            end += 1;
        }
        Fields fields = split(str_slice(script, at, end));
        at = end + 1;
        if (fields.count > 0 && !run_command(arena, &map, &fields)) {
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    Arena arena;
    arena_init(&arena, 1 << 20);
    int status = 2;
    Str text;
    if (argc == 3 && strcmp(argv[1], "script") == 0) {
        status = run_script(&arena, str_from_cstr(argv[2]));
    } else if (argc == 3 && strcmp(argv[1], "listing") == 0) {
        status = 1;
        if (read_text(&arena, str_from_cstr(argv[2]), &text)) {
            Vec lines = nasm_listing_parse(&arena, text);
            for (size_t i = 0; i < lines.count; i++) {
                const NasmListingLine *line = vec_at(&lines, i);
                printf("%d %llu %llu\n", line->line, (unsigned long long)line->offset,
                       (unsigned long long)line->size);
            }
            status = 0;
        }
    } else if (argc == 3 && strcmp(argv[1], "map") == 0) {
        status = 1;
        if (read_text(&arena, str_from_cstr(argv[2]), &text)) {
            DosNasmMap nasm_map = dos_srcmap_parse_map(&arena, text);
            for (size_t i = 0; i < nasm_map.sections.entries.count; i++) {
                const NasmNamedAddress *entry = vec_at(&nasm_map.sections.entries, i);
                printf("section %.*s %llu\n", STR_PRINT(entry->name),
                       (unsigned long long)entry->value);
            }
            for (size_t i = 0; i < nasm_map.symbols.entries.count; i++) {
                const NasmNamedAddress *entry = vec_at(&nasm_map.symbols.entries, i);
                printf("symbol %.*s %llu\n", STR_PRINT(entry->name),
                       (unsigned long long)entry->value);
            }
            status = 0;
        }
    } else {
        fprintf(stderr, "uso: dos_srcmap_tool listing|map|script ARQUIVO\n");
    }
    fflush(stdout);
    arena_free(&arena);
    return status;
}
