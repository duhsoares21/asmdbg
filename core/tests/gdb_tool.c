/*
 * tests/gdb_tool.c — the C side of tests/test_core_gdb.py, which runs the same inputs through
 * the Python version and compares the outputs:
 *
 *     gdb_tool mi FILE          each line of gdb output parsed: a JSON record or "null"
 *     gdb_tool object FILE      the sections and symbols of a COFF or ELF64 object
 *     gdb_tool listing FILE     the lines of a NASM listing with their bytes
 */
#include <stdio.h>
#include <string.h>

#include "base/arena.h"
#include "base/file.h"
#include "base/json.h"
#include "gdb/mi.h"
#include "nasm/listing.h"
#include "nasm/objfile.h"

static void print_str(Str text) {
    fwrite(text.data, 1, text.length, stdout);
}

static void print_mi(Arena *arena, Str text) {
    size_t at = 0;
    while (at < text.length) {
        size_t end = at;
        while (end < text.length && text.data[end] != '\n') {
            end += 1;
        }
        Str line = str_slice(text, at, end);
        at = end + 1;
        MiRecord record;
        if (!mi_parse_line(arena, line, &record)) {
            printf("null\n");
            continue;
        }
        Value *out = value_new_object(arena);
        value_object_set(out, STR_LIT("kind"), value_new_string(arena, mi_kind_name(record.kind)));
        value_object_set(out, STR_LIT("cls"), value_new_string(arena, record.class_name));
        value_object_set(out, STR_LIT("token"), record.has_token
                                                    ? value_new_unsigned(arena, record.token)
                                                    : value_new_null(arena));
        value_object_set(out, STR_LIT("data"), record.data);
        value_object_set(out, STR_LIT("text"), value_new_string(arena, record.text));
        StrBuilder json;
        str_builder_init(&json, arena);
        json_write(&json, out, 0);
        print_str(str_builder_result(&json));
        printf("\n");
    }
}

static bool print_object(Arena *arena, Str data) {
    NasmObject object;
    Error error;
    if (!nasm_object_read(arena, data, &object, &error)) {
        printf("error %s\n", error.message);
        return true;
    }
    for (size_t i = 0; i < object.sections.count; i++) {
        const NasmObjectSection *section = vec_at(&object.sections, i);
        printf("section %.*s %llu\n", STR_PRINT(section->name), (unsigned long long)section->size);
    }
    for (size_t i = 0; i < object.symbols.count; i++) {
        const NasmObjectSymbol *symbol = vec_at(&object.symbols, i);
        printf("symbol %.*s %.*s %llu %d\n", STR_PRINT(symbol->name), STR_PRINT(symbol->section),
               (unsigned long long)symbol->value, symbol->is_global);
    }
    return true;
}

static void print_listing(Arena *arena, Str text) {
    Vec lines = nasm_listing_parse(arena, text);
    for (size_t i = 0; i < lines.count; i++) {
        const NasmListingLine *line = vec_at(&lines, i);
        printf("%d %llu %llu", line->line, (unsigned long long)line->offset,
               (unsigned long long)line->size);
        if (line->code == nullptr) {
            printf(" -");
        } else {
            printf(" ");
            for (uint64_t k = 0; k < line->size; k++) {
                if (line->code[k] < 0) {
                    printf("..");
                } else {
                    printf("%02x", line->code[k]);
                }
            }
        }
        printf("\n");
    }
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "uso: gdb_tool mi|object|listing ARQUIVO\n");
        return 2;
    }
    Arena arena;
    arena_init(&arena, 1 << 20);
    Str text;
    Error error;
    if (!file_read_all(&arena, str_from_cstr(argv[2]), &text, &error)) {
        fprintf(stderr, "%s\n", error.message);
        return 2;
    }
    if (strcmp(argv[1], "mi") == 0) {
        print_mi(&arena, text);
    } else if (strcmp(argv[1], "object") == 0) {
        print_object(&arena, text);
    } else if (strcmp(argv[1], "listing") == 0) {
        print_listing(&arena, text);
    } else {
        fprintf(stderr, "modo desconhecido: %s\n", argv[1]);
        return 2;
    }
    arena_free(&arena);
    return 0;
}
