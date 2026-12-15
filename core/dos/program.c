/*
 * dos/program.c — the source map of a DOS program from its units. See program.h.
 */
#include "dos/program.h"

#include <stdlib.h>

#include "base/file.h"
#include "base/process.h"
#include "dos/machine.h"
#include "dos/omf.h"
#include "nasm/listing.h"
#include "nasm/text.h"

/* ------------------------------------------------------------------ text for the assembler */

/* A path with forward slashes, as written inside `[map all ...]`. */
static Str forward_slashes(Arena *arena, Str path) {
    Str copy = str_copy(arena, path);
    char *data = (char *)copy.data;
    for (size_t i = 0; i < copy.length; i++) {
        if (data[i] == '\\') {
            data[i] = '/';
        }
    }
    return copy;
}

/* In an -f obj listing a segment fixup shows as "[ssss]"; it is two bytes like any other. */
static Str without_segment_fixups(Arena *arena, Str text) {
    Str copy = str_copy(arena, text);
    char *data = (char *)copy.data;
    for (size_t i = 0; i + 6 <= copy.length; i++) {
        if (str_equal(str_slice(copy, i, i + 6), STR_LIT("[ssss]"))) {
            data[i + 1] = data[i + 2] = data[i + 3] = data[i + 4] = '0';
        }
    }
    return copy;
}

/* ------------------------------------------------------------------ lines and labels */

/* An .EXE's labels that the link does not publish: the offset the table computed (data),
   or that of the first listed line of the same section from the label on. A symbol the
   link already placed keeps its address. */
static void add_exe_labels(NasmSourceMap *map, int unit, const NasmUnitListing *listing) {
    const NasmSymbolTable *table = listing->table;
    for (size_t i = 0; i < table->symbols.entries.count; i++) {
        const NasmSymbol *symbol = ((MapEntry *)vec_at(&table->symbols.entries, i))->value;
        if (symbol->kind != NASM_SYMBOL_LABEL || symbol->section.length == 0) {
            continue;
        }
        NasmSourceLine where = { .unit = unit, .section = symbol->section };
        uint64_t base;
        if (!nasm_srcmap_address(map, &where, &base)) {
            continue;                   /* the section is not in the link */
        }
        bool is_known = symbol->has_value;
        uint64_t offset = (uint64_t)symbol->value;
        for (size_t j = symbol->statement; !is_known && j < table->statements.count; j++) {
            const NasmPlacement *placement = vec_at(&table->placement, j);
            if (!str_equal(placement->section, symbol->section)) {
                continue;
            }
            const NasmListingLine *entry = listing->by_line[listing->line_of_statement[j]];
            if (entry != nullptr) {
                offset = entry->offset;
                is_known = true;
            }
        }
        if (is_known) {
            nasm_srcmap_set_symbol_default(map, symbol->name, base + offset);
        }
    }
}

/* ------------------------------------------------------------------ the two layouts */

static bool read_listing(Arena *arena, Str path, bool is_obj, Vec *listing, Error *error) {
    Str text;
    if (!file_read_all(arena, path, &text, error)) {
        return false;
    }
    *listing = nasm_listing_parse(arena, is_obj ? without_segment_fixups(arena, text) : text);
    return true;
}

static bool load_com(Arena *arena, Str folder, DosProgram *program, Error *error) {
    const NasmSymbolTable *table = &program->tables[0];
    const NasmUnit *unit = table->preprocessed->unit;
    Str source = file_join(arena, folder, STR_LIT("pp.asm"));
    Str listing_path = file_join(arena, folder, STR_LIT("pp.lst"));
    Str map_path = file_join(arena, folder, STR_LIT("pp.map"));
    /* The [map] goes at the end, so it does not change the numbering of the listing. */
    Str tail = str_format(arena, "[map all %.*s]\n", STR_PRINT(forward_slashes(arena, map_path)));
    Str map_text;
    Vec listing;
    if (!file_write_all(source, nasm_listing_source_text(arena, table->preprocessed, tail), error)
        || !nasm_listing_assemble(arena, unit, STR_LIT("bin"), source, listing_path,
                     file_join(arena, folder, STR_LIT("pp.bin")), error)
        || !read_listing(arena, listing_path, false, &listing, error)
        || !file_read_all(arena, map_path, &map_text, error)) {
        return false;
    }
    NasmUnitListing indexed;
    nasm_listing_index(arena, table, listing, &indexed);
    nasm_listing_add_code_lines(&program->map, 0, &indexed);
    DosNasmMap nasm_map = dos_srcmap_parse_map(arena, map_text);
    program->load_segment = DOS_PSP_SEGMENT;
    dos_srcmap_set_com_layout(&program->map, &nasm_map, program->load_segment);
    return true;
}

static bool load_exe(Arena *arena, Str folder, DosProgram *program, Error *error) {
    size_t count = program->table_count;
    DosOmfModule *modules = arena_alloc(arena, count * sizeof *modules);
    NasmUnitListing *listings = arena_alloc(arena, count * sizeof *listings);
    for (size_t i = 0; i < count; i++) {
        const NasmSymbolTable *table = &program->tables[i];
        const NasmUnit *unit = table->preprocessed->unit;
        Str source = file_join(arena, folder, str_format(arena, "u%zu.asm", i));
        Str listing_path = file_join(arena, folder, str_format(arena, "u%zu.lst", i));
        Str object_path = file_join(arena, folder, str_format(arena, "u%zu.obj", i));
        Str object;
        Vec listing;
        if (!file_write_all(source, nasm_listing_source_text(arena, table->preprocessed, (Str){ 0 }),
                            error)
            || !nasm_listing_assemble(arena, unit, STR_LIT("obj"), source, listing_path, object_path, error)
            || !read_listing(arena, listing_path, true, &listing, error)
            || !file_read_all(arena, object_path, &object, error)
            || !dos_omf_read(arena, (const uint8_t *)object.data, object.length, unit->source,
                             &modules[i], error)) {
            return false;
        }
        nasm_listing_index(arena, table, listing, &listings[i]);
        nasm_listing_add_code_lines(&program->map, (int)i, &listings[i]);
    }
    DosOmfLink link;
    if (!dos_omf_link(arena, modules, (int)count, &link, error)) {
        return false;
    }
    program->load_segment = DOS_PSP_SEGMENT + 0x10;
    dos_srcmap_set_exe_layout(&program->map, &link, program->load_segment);
    for (size_t i = 0; i < count; i++) {
        add_exe_labels(&program->map, (int)i, &listings[i]);
    }
    return true;
}

bool dos_program_load(Arena *arena, const NasmUnit *units, size_t unit_count, bool is_exe,
                      DosProgram *program, Error *error) {
    *program = (DosProgram){ 0 };
    nasm_srcmap_init(&program->map, arena);
    if (unit_count == 0) {
        error_set(error, "nenhum fonte .asm para o programa DOS");
        return false;
    }
    program->table_count = is_exe ? unit_count : 1;
    program->tables = arena_alloc(arena, program->table_count * sizeof *program->tables);
    for (size_t i = 0; i < program->table_count; i++) {
        if (!nasm_load_unit(arena, &units[i], &program->tables[i], error)) {
            return false;
        }
    }
    Str folder;
    if (!file_make_temp_folder(arena, &folder, error)) {
        return false;
    }
    bool ok = is_exe ? load_exe(arena, folder, program, error)
                     : load_com(arena, folder, program, error);
    file_remove_temp_folder(folder);
    if (ok) {
        nasm_srcmap_reindex(&program->map);
    }
    return ok;
}

uint64_t dos_program_symbol_size(void *program, Str name) {
    const DosProgram *self = program;
    Str key = str_trim(name);
    for (size_t i = 0; i < self->table_count; i++) {
        const NasmSymbol *symbol = map_get(&self->tables[i].symbols, key);
        if (symbol != nullptr && symbol->has_size && symbol->size != 0) {
            return (uint64_t)symbol->size;
        }
    }
    return 0;
}
