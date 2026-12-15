/*
 * nasm/srcmap.c — the address <-> source line map. See srcmap.h.
 */
#include "nasm/srcmap.h"

#include <string.h>

#include "base/file.h"

/* ------------------------------------------------------------------ names with addresses */

void nasm_address_list_init(NasmAddressList *list, Arena *arena) {
    list->arena = arena;
    vec_init(&list->entries, arena, sizeof(NasmNamedAddress));
    map_init(&list->index, arena);
}

void nasm_address_list_put(NasmAddressList *list, Str name, uint64_t value) {
    uintptr_t found = (uintptr_t)map_get(&list->index, name);
    if (found != 0) {
        ((NasmNamedAddress *)vec_at(&list->entries, found - 1))->value = value;
        return;
    }
    Str copy = str_copy(list->arena, name);
    *(NasmNamedAddress *)vec_push(&list->entries) = (NasmNamedAddress){ copy, value };
    map_put(&list->index, copy, (void *)(uintptr_t)list->entries.count);
}

bool nasm_address_list_get(const NasmAddressList *list, Str name, uint64_t *value) {
    uintptr_t found = (uintptr_t)map_get(&list->index, name);
    if (found == 0) {
        return false;
    }
    *value = ((NasmNamedAddress *)vec_at(&list->entries, found - 1))->value;
    return true;
}

/* ------------------------------------------------------------------ building the map */

void nasm_srcmap_init(NasmSourceMap *map, Arena *arena) {
    *map = (NasmSourceMap){ .arena = arena };
    vec_init(&map->lines, arena, sizeof(NasmSourceLine));
    vec_init(&map->bases, arena, sizeof(NasmSectionBase));
    vec_init(&map->mismatches, arena, sizeof(NasmMismatch));
    nasm_address_list_init(&map->symbols, arena);
}

void nasm_srcmap_add_line(NasmSourceMap *map, const NasmSourceLine *line) {
    NasmSourceLine *copy = vec_push(&map->lines);
    *copy = *line;
    copy->section = str_copy(map->arena, line->section);
    copy->file = str_copy(map->arena, line->file);
    copy->text = str_copy(map->arena, line->text);
    if (line->code != nullptr) {
        int16_t *code = arena_alloc(map->arena, line->size * sizeof *code + 1);
        memcpy(code, line->code, line->size * sizeof *code);
        copy->code = code;
    }
}

static size_t find_base(const NasmSourceMap *map, int unit, Str section) {
    for (size_t i = 0; i < map->bases.count; i++) {
        const NasmSectionBase *base = vec_at(&map->bases, i);
        if (base->unit == unit && str_equal(base->section, section)) {
            return i;
        }
    }
    return SIZE_MAX;
}

void nasm_srcmap_set_base(NasmSourceMap *map, int unit, Str section, uint64_t address) {
    size_t found = find_base(map, unit, section);
    if (found == SIZE_MAX) {
        *(NasmSectionBase *)vec_push(&map->bases) =
            (NasmSectionBase){ unit, str_copy(map->arena, section), address };
        return;
    }
    ((NasmSectionBase *)vec_at(&map->bases, found))->address = address;
}

static void remove_base(NasmSourceMap *map, size_t index) {
    NasmSectionBase *items = map->bases.items;
    memmove(items + index, items + index + 1, (map->bases.count - index - 1) * sizeof *items);
    map->bases.count -= 1;
}

void nasm_srcmap_set_symbol(NasmSourceMap *map, Str name, uint64_t address) {
    nasm_address_list_put(&map->symbols, name, address);
}

void nasm_srcmap_set_symbol_default(NasmSourceMap *map, Str name, uint64_t address) {
    uint64_t existing;
    if (!nasm_address_list_get(&map->symbols, name, &existing)) {
        nasm_srcmap_set_symbol(map, name, address);
    }
}

bool nasm_srcmap_address(const NasmSourceMap *map, const NasmSourceLine *line,
                         uint64_t *address) {
    size_t found = find_base(map, line->unit, line->section);
    if (found == SIZE_MAX) {
        return false;
    }
    *address = ((const NasmSectionBase *)vec_at(&map->bases, found))->address + line->offset;
    return true;
}

void nasm_srcmap_reindex(NasmSourceMap *map) {
    size_t capacity = map->lines.count + 1;
    map->sorted_addresses = arena_alloc(map->arena, capacity * sizeof(uint64_t));
    map->sorted_lines = arena_alloc(map->arena, capacity * sizeof(NasmSourceLine *));
    map->sorted_count = 0;
    /* Insertion sort by address: stable, so lines at one address keep their order. */
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *line = vec_at(&map->lines, i);
        uint64_t address;
        if (!nasm_srcmap_address(map, line, &address)) {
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

/* ------------------------------------------------------------------ checking the program */

static bool line_matches(const NasmSourceLine *line, const uint8_t *memory) {
    for (size_t k = 0; k < line->size; k++) {
        if (line->code[k] >= 0 && line->code[k] != memory[k]) {
            return false;
        }
    }
    return true;
}

/* Whether the bytes of one (unit, section) in memory are those of its listed lines. */
static bool section_matches(NasmSourceMap *map, int unit, Str section, uint64_t base,
                            NasmReadMemory read, void *context) {
    uint64_t start = UINT64_MAX;
    uint64_t end = 0;
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *line = vec_at(&map->lines, i);
        if (line->code != nullptr && line->unit == unit && str_equal(line->section, section)) {
            start = line->offset < start ? line->offset : start;
            end = line->offset + line->size > end ? line->offset + line->size : end;
        }
    }
    if (start >= end) {
        return true;
    }
    uint8_t *memory = arena_alloc(map->arena, end - start);
    if (!read(context, base + start, end - start, memory)) {
        return true;                    /* cannot tell: keep the section */
    }
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *line = vec_at(&map->lines, i);
        if (line->code != nullptr && line->unit == unit && str_equal(line->section, section)
            && !line_matches(line, memory + (line->offset - start))) {
            return false;
        }
    }
    return true;
}

void nasm_srcmap_verify(NasmSourceMap *map, NasmReadMemory read, void *context) {
    /* Each (unit, section) once, in the order of its first line. */
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *line = vec_at(&map->lines, i);
        bool is_first = true;
        for (size_t j = 0; j < i && is_first; j++) {
            const NasmSourceLine *earlier = vec_at(&map->lines, j);
            is_first = earlier->unit != line->unit || !str_equal(earlier->section, line->section);
        }
        size_t base = find_base(map, line->unit, line->section);
        if (!is_first || base == SIZE_MAX) {
            continue;
        }
        uint64_t address = ((NasmSectionBase *)vec_at(&map->bases, base))->address;
        if (!section_matches(map, line->unit, line->section, address, read, context)) {
            remove_base(map, base);
            *(NasmMismatch *)vec_push(&map->mismatches) = (NasmMismatch){ line->unit,
                                                                          line->section };
        }
    }
    nasm_srcmap_reindex(map);
}

bool nasm_srcmap_is_mismatched_line(const NasmSourceMap *map, Str file, int line) {
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *source = vec_at(&map->lines, i);
        if (source->line != line || !file_same_path(source->file, file)) {
            continue;
        }
        for (size_t m = 0; m < map->mismatches.count; m++) {
            const NasmMismatch *mismatch = vec_at(&map->mismatches, m);
            if (mismatch->unit == source->unit && str_equal(mismatch->section, source->section)) {
                return true;
            }
        }
    }
    return false;
}

/* ------------------------------------------------------------------ questions */

const NasmSourceLine *nasm_srcmap_lookup(const NasmSourceMap *map, uint64_t address) {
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
    const NasmSourceLine *line = map->sorted_lines[low - 1];
    return address < map->sorted_addresses[low - 1] + line->size ? line : nullptr;
}

Vec nasm_srcmap_addresses_for(Arena *arena, const NasmSourceMap *map, Str file, int line) {
    Vec addresses;
    vec_init(&addresses, arena, sizeof(uint64_t));
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *source = vec_at(&map->lines, i);
        uint64_t address;
        if (source->line != line || !file_same_path(source->file, file)
            || !nasm_srcmap_address(map, source, &address)) {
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

Vec nasm_srcmap_lines_of(Arena *arena, const NasmSourceMap *map, Str file) {
    Vec lines;
    vec_init(&lines, arena, sizeof(NasmLineAddresses));
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *source = vec_at(&map->lines, i);
        uint64_t address;
        if (!file_same_path(source->file, file) || !nasm_srcmap_address(map, source, &address)) {
            continue;
        }
        NasmLineAddresses *entry = nullptr;
        for (size_t j = 0; j < lines.count && entry == nullptr; j++) {
            NasmLineAddresses *existing = vec_at(&lines, j);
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

bool nasm_srcmap_symbol_address(const NasmSourceMap *map, Str name, uint64_t *address) {
    return nasm_address_list_get(&map->symbols, name, address);
}

Str nasm_srcmap_symbol_at(const NasmSourceMap *map, uint64_t address) {
    Str best_name = STR_LIT("");
    bool found = false;
    uint64_t best = 0;
    for (size_t i = 0; i < map->symbols.entries.count; i++) {
        const NasmNamedAddress *symbol = vec_at(&map->symbols.entries, i);
        if (symbol->value <= address && (!found || symbol->value > best)
            && !str_starts_with(symbol->name, STR_LIT(".."))) {
            best = symbol->value;
            best_name = symbol->name;
            found = true;
        }
    }
    return best_name;
}

bool nasm_srcmap_first_address_in(const NasmSourceMap *map, uint64_t start, uint64_t end,
                                  uint64_t *address) {
    for (size_t i = 0; i < map->sorted_count; i++) {
        if (map->sorted_addresses[i] >= start && map->sorted_addresses[i] <= end) {
            *address = map->sorted_addresses[i];
            return true;
        }
    }
    return false;
}
