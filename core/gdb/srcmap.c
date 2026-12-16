/*
 * gdb/srcmap.c — assembling each unit again and placing its sections. See srcmap.h.
 */
#include "gdb/srcmap.h"

#include <stdlib.h>
#include <string.h>

#include "base/file.h"
#include "nasm/listing.h"

static bool build_unit(Arena *arena, int index, const NasmSymbolTable *table, GdbSourceMap *map,
                       Error *error) {
    const NasmUnit *unit = table->preprocessed->unit;
    Str folder;
    if (!file_make_temp_folder(arena, &folder, error)) {
        return false;
    }
    Str source = file_join(arena, folder, STR_LIT("pp.asm"));
    Str listing_path = file_join(arena, folder, STR_LIT("pp.lst"));
    Str object_path = file_join(arena, folder, STR_LIT("pp.o"));
    Str listing_text;
    Str object_data;
    bool ok = file_write_all(source, nasm_listing_source_text(arena, table->preprocessed,
                                                              (Str){ 0 }), error)
              && nasm_listing_assemble(arena, unit, unit->format, source, listing_path,
                                       object_path, error)
              && file_read_all(arena, listing_path, &listing_text, error)
              && file_read_all(arena, object_path, &object_data, error)
              && nasm_object_read(arena, object_data, &map->objects[index], error);
    file_remove_temp_folder(folder);
    if (!ok) {
        return false;
    }
    NasmUnitListing listing;
    nasm_listing_index(arena, table, nasm_listing_parse(arena, listing_text), &listing);
    nasm_listing_add_code_lines(&map->map, index, &listing);
    return true;
}

bool gdb_srcmap_build(Arena *arena, const NasmSymbolTable *tables, size_t count,
                      GdbSourceMap *map, Error *error) {
    *map = (GdbSourceMap){ .unit_count = count };
    nasm_srcmap_init(&map->map, arena);
    map->objects = arena_alloc(arena, (count + 1) * sizeof(NasmObject));
    for (size_t i = 0; i < count; i++) {
        if (!build_unit(arena, (int)i, &tables[i], map, error)) {
            return false;
        }
    }
    nasm_srcmap_reindex(&map->map);
    return true;
}

/* ------------------------------------------------------------------ resolving the bases */

/* The order labels are tried in: globals, then names not starting with "..", then by name
   (the Python version's sort key). */
static int compare_candidates(const void *a, const void *b) {
    const NasmObjectSymbol *x = *(const NasmObjectSymbol *const *)a;
    const NasmObjectSymbol *y = *(const NasmObjectSymbol *const *)b;
    if (x->is_global != y->is_global) {
        return x->is_global ? -1 : 1;
    }
    bool x_special = str_starts_with(x->name, STR_LIT(".."));
    bool y_special = str_starts_with(y->name, STR_LIT(".."));
    if (x_special != y_special) {
        return x_special ? 1 : -1;
    }
    size_t common = x->name.length < y->name.length ? x->name.length : y->name.length;
    int order = memcmp(x->name.data, y->name.data, common);
    if (order != 0) {
        return order;
    }
    return (x->name.length > y->name.length) - (x->name.length < y->name.length);
}

static bool unit_has_code_in(const NasmSourceMap *map, int unit, Str section) {
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *line = vec_at(&map->lines, i);
        if (line->unit == unit && str_equal(line->section, section)) {
            return true;
        }
    }
    return false;
}

static void resolve_section(GdbSourceMap *map, int unit, Str section, GdbAddressOf address_of,
                            void *context) {
    const NasmObject *object = &map->objects[unit];
    const NasmObjectSymbol **candidates =
        arena_alloc(map->map.arena, (object->symbols.count + 1) * sizeof *candidates);
    size_t count = 0;
    for (size_t i = 0; i < object->symbols.count; i++) {
        const NasmObjectSymbol *symbol = vec_at(&object->symbols, i);
        if (str_equal(symbol->section, section)) {
            candidates[count++] = symbol;
        }
    }
    qsort(candidates, count, sizeof *candidates, compare_candidates);
    for (size_t i = 0; i < count; i++) {
        uint64_t address;
        if (address_of(context, candidates[i]->name, &address)) {
            nasm_srcmap_set_base(&map->map, unit, section, address - candidates[i]->value);
            return;
        }
    }
}

void gdb_srcmap_resolve(GdbSourceMap *map, GdbAddressOf address_of, void *context) {
    for (size_t u = 0; u < map->unit_count; u++) {
        const NasmObject *object = &map->objects[u];
        for (size_t s = 0; s < object->sections.count; s++) {
            Str section = ((const NasmObjectSection *)vec_at(&object->sections, s))->name;
            if (unit_has_code_in(&map->map, (int)u, section)) {
                resolve_section(map, (int)u, section, address_of, context);
            }
        }
    }
    nasm_srcmap_reindex(&map->map);
}
