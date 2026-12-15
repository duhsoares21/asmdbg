/*
 * dos/program.c — the source map of a DOS program from its units. See program.h.
 */
#include "dos/program.h"

#include <stdlib.h>

#include "base/file.h"
#include "base/process.h"
#include "dos/machine.h"
#include "dos/omf.h"
#include "nasm/text.h"

/* ------------------------------------------------------------------ assembling again */

/* The preprocessed text, one line each, as nasm -E wrote it. */
static Str preprocessed_text(Arena *arena, const NasmPreprocessed *preprocessed, Str tail) {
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

/* Runs `nasm -f FORMAT -l LISTING -o OUTPUT SOURCE` in the unit's folder. */
static bool assemble(Arena *arena, const NasmUnit *unit, Str format, Str source, Str listing,
                     Str output, Error *error) {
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

/*
 * The listing by line number, and the statement of each line. The parser skips blank lines,
 * so statement k is the k-th line of the text that is not blank.
 */
typedef struct {
    const NasmSymbolTable *table;
    Vec listing;                        /* DosListingLine, sorted by line */
    const DosListingLine **by_line;     /* [line] -> listing entry or nullptr; from 1 */
    int *statement_of_line;             /* [line] -> statement index or -1 */
    int *line_of_statement;             /* [statement] -> line */
    size_t line_count;
} UnitListing;

static int compare_listing_lines(const void *a, const void *b) {
    const DosListingLine *x = a;
    const DosListingLine *y = b;
    return (x->line > y->line) - (x->line < y->line);
}

static void index_listing(Arena *arena, const NasmSymbolTable *table, Vec listing,
                          UnitListing *out) {
    const Vec *lines = &table->preprocessed->lines;
    size_t count = lines->count;
    *out = (UnitListing){ .table = table, .listing = listing, .line_count = count };
    qsort(listing.items, listing.count, sizeof(DosListingLine), compare_listing_lines);
    out->by_line = arena_alloc(arena, (count + 2) * sizeof *out->by_line);
    out->statement_of_line = arena_alloc(arena, (count + 2) * sizeof(int));
    out->line_of_statement = arena_alloc(arena, (count + 1) * sizeof(int));
    for (size_t n = 0; n <= count + 1; n++) {
        out->by_line[n] = nullptr;
        out->statement_of_line[n] = -1;
    }
    int statement = 0;
    for (size_t n = 1; n <= count; n++) {
        const NasmLine *line = vec_at(lines, n - 1);
        if (nasm_trim(line->text).length > 0) {
            out->statement_of_line[n] = statement;
            out->line_of_statement[statement] = (int)n;
            statement += 1;
        }
    }
    for (size_t i = 0; i < listing.count; i++) {
        const DosListingLine *entry = vec_at(&listing, i);
        if (entry->line >= 1 && (size_t)entry->line <= count) {
            out->by_line[entry->line] = entry;
        }
    }
}

/* The map's lines: the listed statements that are instructions and emit bytes. */
static void add_code_lines(DosSourceMap *map, int unit, const UnitListing *listing) {
    const NasmSymbolTable *table = listing->table;
    for (size_t i = 0; i < listing->listing.count; i++) {
        const DosListingLine *entry = vec_at(&listing->listing, i);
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
        DosSourceLine line = {
            .unit = unit,
            .statement = index,
            .section = placement->section,
            .offset = entry->offset,
            .size = entry->size,
            .file = statement->line->site.file,
            .line = statement->line->site.line,
            .text = nasm_trim(statement->line->text),
        };
        dos_srcmap_add_line(map, &line);
    }
}

/* An .EXE's labels that the link does not publish: the offset the table computed (data),
   or that of the first listed line of the same section from the label on. A symbol the
   link already placed keeps its address. */
static void add_exe_labels(DosSourceMap *map, int unit, const UnitListing *listing) {
    const NasmSymbolTable *table = listing->table;
    for (size_t i = 0; i < table->symbols.entries.count; i++) {
        const NasmSymbol *symbol = ((MapEntry *)vec_at(&table->symbols.entries, i))->value;
        if (symbol->kind != NASM_SYMBOL_LABEL || symbol->section.length == 0) {
            continue;
        }
        DosSourceLine where = { .unit = unit, .section = symbol->section };
        uint64_t base;
        if (!dos_srcmap_address(map, &where, &base)) {
            continue;                   /* the section is not in the link */
        }
        bool is_known = symbol->has_value;
        uint64_t offset = (uint64_t)symbol->value;
        for (size_t j = symbol->statement; !is_known && j < table->statements.count; j++) {
            const NasmPlacement *placement = vec_at(&table->placement, j);
            if (!str_equal(placement->section, symbol->section)) {
                continue;
            }
            const DosListingLine *entry = listing->by_line[listing->line_of_statement[j]];
            if (entry != nullptr) {
                offset = entry->offset;
                is_known = true;
            }
        }
        if (is_known) {
            dos_srcmap_set_symbol_default(map, symbol->name, base + offset);
        }
    }
}

/* ------------------------------------------------------------------ the two layouts */

static bool read_listing(Arena *arena, Str path, bool is_obj, Vec *listing, Error *error) {
    Str text;
    if (!file_read_all(arena, path, &text, error)) {
        return false;
    }
    *listing = dos_srcmap_parse_listing(arena, is_obj ? without_segment_fixups(arena, text) : text);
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
    if (!file_write_all(source, preprocessed_text(arena, table->preprocessed, tail), error)
        || !assemble(arena, unit, STR_LIT("bin"), source, listing_path,
                     file_join(arena, folder, STR_LIT("pp.bin")), error)
        || !read_listing(arena, listing_path, false, &listing, error)
        || !file_read_all(arena, map_path, &map_text, error)) {
        return false;
    }
    UnitListing indexed;
    index_listing(arena, table, listing, &indexed);
    add_code_lines(&program->map, 0, &indexed);
    DosNasmMap nasm_map = dos_srcmap_parse_map(arena, map_text);
    program->load_segment = DOS_PSP_SEGMENT;
    dos_srcmap_set_com_layout(&program->map, &nasm_map, program->load_segment);
    return true;
}

static bool load_exe(Arena *arena, Str folder, DosProgram *program, Error *error) {
    size_t count = program->table_count;
    DosOmfModule *modules = arena_alloc(arena, count * sizeof *modules);
    UnitListing *listings = arena_alloc(arena, count * sizeof *listings);
    for (size_t i = 0; i < count; i++) {
        const NasmSymbolTable *table = &program->tables[i];
        const NasmUnit *unit = table->preprocessed->unit;
        Str source = file_join(arena, folder, str_format(arena, "u%zu.asm", i));
        Str listing_path = file_join(arena, folder, str_format(arena, "u%zu.lst", i));
        Str object_path = file_join(arena, folder, str_format(arena, "u%zu.obj", i));
        Str object;
        Vec listing;
        if (!file_write_all(source, preprocessed_text(arena, table->preprocessed, (Str){ 0 }),
                            error)
            || !assemble(arena, unit, STR_LIT("obj"), source, listing_path, object_path, error)
            || !read_listing(arena, listing_path, true, &listing, error)
            || !file_read_all(arena, object_path, &object, error)
            || !dos_omf_read(arena, (const uint8_t *)object.data, object.length, unit->source,
                             &modules[i], error)) {
            return false;
        }
        index_listing(arena, table, listing, &listings[i]);
        add_code_lines(&program->map, (int)i, &listings[i]);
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
    dos_srcmap_init(&program->map, arena);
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
        dos_srcmap_reindex(&program->map);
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
