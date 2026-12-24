/*
 * server/timeflow_file.c — the TimeFlow commands about the recorded program and the .tflow
 * file: the info a live recording is read with (built at flow_start), saving and opening,
 * the screen at a tick, and the recorded sources, symbols and static facts. See timeflow.h.
 */
#include "server/timeflow.h"

#include <stdlib.h>
#include <string.h>

#include "analysis/facts.h"
#include "analysis/program.h"
#include "base/file.h"
#include "base/map.h"
#include "dos/cp437.h"
#include "dos/flow.h"
#include "dos/program.h"
#include "nasm/srcmap.h"
#include "nasm/symbols.h"
#include "server/protocol.h"
#include "timeflow/replay.h"

static_assert((int)FACT_READ == (int)TF_FACT_READ && (int)FACT_WRITE == (int)TF_FACT_WRITE
              && (int)FACT_INDEX == (int)TF_FACT_INDEX
              && (int)FACT_POINTER == (int)TF_FACT_POINTER
              && (int)FACT_CONDITION == (int)TF_FACT_CONDITION
              && (int)FACT_LOOP == (int)TF_FACT_LOOP);

/* ------------------------------------------------------------------ the info */

/* The index of the source `path`, read from disk the first time (empty if unreadable). */
static uint32_t source_index(TfInfo *info, Arena *scratch, Str path) {
    for (size_t i = 0; i < info->sources.count; i++) {
        if (file_same_path(((TfSource *)vec_at(&info->sources, i))->path, path)) {
            return (uint32_t)i;
        }
    }
    Str text = STR_LIT("");
    Error ignored;
    if (!file_read_all(scratch, path, &text, &ignored)) {
        text = STR_LIT("");
    }
    return tf_info_add_source(info, path, text);
}

/* The byte size of a data symbol: its declared size, else the size of one item (dw = 2),
   else 1. */
static uint64_t symbol_size(const DosProgram *program, Str name) {
    uint64_t size = dos_program_symbol_size((void *)program, name);
    for (size_t t = 0; size == 0 && t < program->table_count; t++) {
        const NasmSymbol *symbol = map_get(&program->tables[t].symbols, name);
        if (symbol != nullptr && symbol->kind == NASM_SYMBOL_LABEL) {
            size = symbol->unit > 0 ? (uint64_t)symbol->unit : 1;
        }
    }
    return size > 0 ? size : 1;
}

/* The static facts, placed at the address of their instruction. */
static void add_facts(TfInfo *info, Arena *scratch, const Project *project,
                      const DosProgram *program) {
    Vec tables;
    vec_init(&tables, scratch, sizeof(NasmSymbolTable));
    for (size_t t = 0; t < program->table_count; t++) {
        *(NasmSymbolTable *)vec_push(&tables) = program->tables[t];
    }
    Program analysed;
    program_init(&analysed, scratch, project, &tables);
    Vec facts = facts_collect(scratch, &analysed);

    const NasmSourceMap *map = &program->map;
    Map places;                 /* "unit:statement" -> uint64_t address */
    map_init(&places, scratch);
    for (size_t i = 0; i < map->lines.count; i++) {
        const NasmSourceLine *line = vec_at(&map->lines, i);
        uint64_t address;
        Str key = str_format(scratch, "%d:%d", line->unit, line->statement);
        if (map_get(&places, key) == nullptr && nasm_srcmap_address(map, line, &address)) {
            uint64_t *place = arena_alloc(scratch, sizeof *place);
            *place = address;
            map_put(&places, key, place);
        }
    }
    for (size_t i = 0; i < facts.count; i++) {
        const StaticFact *fact = vec_at(&facts, i);
        Str key = str_format(scratch, "%zu:%zu", fact->unit, fact->statement);
        const uint64_t *address = map_get(&places, key);
        if (address != nullptr && tf_info_symbol(info, fact->symbol) != nullptr) {
            tf_info_add_fact(info, *address, fact->symbol, fact->flags);
        }
    }
}

void timeflow_build_info(Server *server, uint64_t ring) {
    if (server->has_flow_info) {
        arena_free(&server->flow_info_arena);
    }
    arena_init(&server->flow_info_arena, 256 * 1024);
    server->has_flow_info = true;
    TfInfo *info = &server->flow_info;
    Arena *arena = &server->flow_info_arena;
    tf_info_init(info, arena);
    info->machine = STR_LIT("dos");
    info->program = str_copy(arena, server->program);
    info->root = server->has_project ? str_copy(arena, server->project.root) : STR_LIT("");
    info->ring = ring;
    if (!server->has_dos_program) {
        tf_info_finish(info);
        return;
    }
    Arena scratch;
    arena_init(&scratch, 256 * 1024);
    const DosProgram *program = &server->dos_program;
    const NasmSourceMap *map = &program->map;
    for (size_t i = 0; i < map->sorted_count; i++) {
        const NasmSourceLine *line = map->sorted_lines[i];
        uint32_t source = source_index(info, &scratch, line->file);
        tf_info_add_line(info, map->sorted_addresses[i], (uint32_t)line->size, source,
                         line->line, line->text);
    }
    for (size_t t = 0; t < program->table_count; t++) {
        const NasmPreprocessed *preprocessed = program->tables[t].preprocessed;
        for (size_t f = 0; preprocessed != nullptr && f < preprocessed->scan.files.count; f++) {
            Str path = file_full_path(&scratch, *(Str *)vec_at(&preprocessed->scan.files, f));
            (void)source_index(info, &scratch, path);
        }
    }
    for (size_t i = 0; i < map->symbols.entries.count; i++) {
        const NasmNamedAddress *symbol = vec_at(&map->symbols.entries, i);
        tf_info_add_symbol(info, symbol->name, symbol->value, symbol_size(program, symbol->name));
    }
    if (server->has_project) {
        add_facts(info, &scratch, &server->project, program);
    }
    tf_info_finish(info);
    arena_free(&scratch);
}

/* ------------------------------------------------------------------ saving and opening */

bool timeflow_save(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error) {
    Str path;
    TimeflowView view;
    if (!protocol_string(args, "path", &path, error) || !timeflow_view(server, &view, error)) {
        return false;
    }
    Str full = file_full_path(arena, path);
    const Value *window = protocol_value(args, "view");
    if (window != nullptr && window->kind == VALUE_STRING) {
        tf_info_set_view(timeflow_own_info(server), window->string);
    }
    if (view.screens_lock != nullptr) {
        mutex_lock(view.screens_lock);
    }
    bool is_saved = tf_file_save_with(full, view.info, view.recording, view.screens, error);
    if (view.screens_lock != nullptr) {
        mutex_unlock(view.screens_lock);
    }
    if (!is_saved) {
        return false;
    }
    FileStamp stamp = { 0 };
    (void)file_stamp(full, &stamp);
    *result = value_new_object(arena);
    protocol_set_string(*result, arena, "path", full);
    protocol_set_unsigned(*result, arena, "bytes", stamp.size);
    return true;
}

bool timeflow_open(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error) {
    Str path;
    if (!protocol_string(args, "path", &path, error)) {
        return false;
    }
    Str full = file_full_path(arena, path);
    timeflow_close_file(server);
    arena_init(&server->flow_file_arena, 256 * 1024);
    if (!tf_file_load_with(full, &server->flow_file_arena, &server->flow_file_info,
                           &server->flow_file_recording, &server->flow_file_screens, error)) {
        arena_free(&server->flow_file_arena);
        return false;
    }
    Str machine = server->flow_file_info.machine;
    if (!str_equal(machine, STR_LIT("dos")) && !str_equal(machine, STR_LIT("x64"))) {
        error_set(error, "%.*s: gravacao de uma maquina que este asmdbg nao conhece (%.*s)",
                  STR_PRINT(file_name_of(full)), STR_PRINT(machine));
        tf_recording_free(&server->flow_file_recording);
        tf_screens_free(&server->flow_file_screens);
        arena_free(&server->flow_file_arena);
        return false;
    }
    server->flow_file_path = str_copy(&server->flow_file_arena, full);
    server->has_flow_file = true;
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    *result = timeflow_status_of(arena, &view);
    protocol_set_string(*result, arena, "machine", view.info->machine);
    protocol_set_string(*result, arena, "program", view.info->program);
    protocol_set_string(*result, arena, "root", view.info->root);
    protocol_set_string_or_null(*result, arena, "view", view.info->view);
    return true;
}

bool timeflow_view_state(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                         Value **result, Error *error) {
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    *result = value_new_object(arena);
    protocol_set_string_or_null(*result, arena, "view", view.info->view);
    return true;
}

bool timeflow_close(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                    Value **result, [[maybe_unused]] Error *error) {
    bool was_open = server->has_flow_file;
    timeflow_close_file(server);
    *result = value_new_object(arena);
    protocol_set_bool(*result, arena, "closed", was_open);
    return true;
}

/* ------------------------------------------------------------------ the screen */

/* `size` bytes of memory at `tick` (zeros outside the recorded memory). */
static uint8_t *memory_at(Arena *arena, const TfIndex *index, uint64_t tick, uint64_t address,
                          size_t size) {
    uint8_t *bytes = arena_alloc(arena, size + 1);
    if (!tf_index_memory(index, tick, address, size, bytes)) {
        memset(bytes, 0, size);
    }
    return bytes;
}

static bool is_text_mode(uint8_t mode) {
    return mode <= 3 || mode == 7;
}

/* The screen as the `screen` command shows the live one, from the recorded memory: the
   BIOS data area (mode, size, cursor), the video memory and the palette. */
bool timeflow_screen(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error) {
    TimeflowView view;
    uint64_t tick;
    if (!timeflow_view(server, &view, error)
        || !timeflow_covered_tick(view.recording, args, &tick, error)) {
        return false;
    }
    if (!timeflow_is_dos(&view)) {
        return timeflow_screen_capture(server, arena, &view, tick, args, result, error);
    }
    const TfIndex *index = timeflow_index(server, &view);
    const uint8_t *bda = memory_at(arena, index, tick, 0x400, 0x100);
    uint8_t mode = bda[0x49];
    Value *screen = value_new_object(arena);
    protocol_set_unsigned(screen, arena, "tick", tick);
    protocol_set_integer(screen, arena, "mode", mode);
    Value *cursor = value_new_array(arena);
    value_array_push(cursor, value_new_integer(arena, bda[0x51]));
    value_array_push(cursor, value_new_integer(arena, bda[0x50]));
    protocol_set(screen, "cursor", cursor);
    *result = screen;
    if (mode == 0x13) {
        protocol_set_integer(screen, arena, "width", 320);
        protocol_set_integer(screen, arena, "height", 200);
        if (protocol_optional_bool(args, "pixels", false)) {
            const uint8_t *raw = memory_at(arena, index, tick, 0xA0000, 64000);
            protocol_set_string(screen, arena, "pixels",
                                protocol_base64(arena, (Str){ (const char *)raw, 64000 }));
            const uint8_t *colors = memory_at(arena, index, tick, DOS_FLOW_PALETTE,
                                              DOS_FLOW_PALETTE_SIZE);
            Value *palette = value_new_array(arena);
            for (int c = 0; c < 256; c++) {
                Value *color = value_new_array(arena);
                for (int k = 0; k < 3; k++) {
                    value_array_push(color, value_new_integer(arena, colors[c * 3 + k]));
                }
                value_array_push(palette, color);
            }
            protocol_set(screen, "palette", palette);
        }
        return true;
    }
    int columns = bda[0x4A];
    int rows = bda[0x84] + 1;
    size_t size = (size_t)columns * (size_t)rows * 2;
    const uint8_t *raw = memory_at(arena, index, tick, 0xB8000, size);
    Value *text = value_new_array(arena);
    for (int r = 0; is_text_mode(mode) && r < rows; r++) {
        const uint8_t *cell = raw + (size_t)(r * columns) * 2;
        int length = columns;
        while (length > 0 && dos_cp437_is_space(cell[(length - 1) * 2])) {
            length -= 1;
        }
        StrBuilder line;
        str_builder_init(&line, arena);
        for (int column = 0; column < length; column++) {
            dos_cp437_append_utf8(&line, cell[column * 2]);
        }
        value_array_push(text, value_new_string(arena, str_builder_result(&line)));
    }
    protocol_set_integer(screen, arena, "cols", columns);
    protocol_set_integer(screen, arena, "rows", rows);
    protocol_set(screen, "text", text);
    protocol_set_string(screen, arena, "cells",
                        protocol_base64(arena, (Str){ (const char *)raw, size }));
    return true;
}

/* ------------------------------------------------------------------ the recorded program */

bool timeflow_sources(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                      Value **result, Error *error) {
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < view.info->sources.count; i++) {
        const TfSource *source = vec_at(&view.info->sources, i);
        value_array_push(list, value_new_string(arena, source->path));
    }
    *result = value_new_object(arena);
    protocol_set(*result, "sources", list);
    return true;
}

bool timeflow_source(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error) {
    TimeflowView view;
    Str file;
    if (!protocol_string(args, "file", &file, error) || !timeflow_view(server, &view, error)) {
        return false;
    }
    const TfSource *source = tf_info_source(view.info, file);
    if (source == nullptr) {
        error_set(error, "%.*s nao esta na gravacao", STR_PRINT(file_name_of(file)));
        return false;
    }
    *result = value_new_object(arena);
    protocol_set_string(*result, arena, "file", source->path);
    protocol_set_string(*result, arena, "text", source->text);
    return true;
}

static int compare_symbol_addresses(const void *left, const void *right) {
    const TfSymbol *a = *(const TfSymbol *const *)left;
    const TfSymbol *b = *(const TfSymbol *const *)right;
    return a->address < b->address ? -1 : a->address > b->address;
}

/* How many kept writes of the program fall in each symbol (in info order). An x86-64
   program has many named variables outside the project (CRT, runtime): the window shows
   first the ones the project's code wrote. */
static uint64_t *count_writes(Arena *arena, const TimeflowView *view) {
    const Vec *symbols = &view->info->symbols;
    uint64_t *counts = arena_alloc(arena, (symbols->count + 1) * sizeof *counts);
    const TfSymbol **sorted = arena_alloc(arena, (symbols->count + 1) * sizeof *sorted);
    for (size_t i = 0; i < symbols->count; i++) {
        sorted[i] = vec_at(symbols, i);
    }
    qsort(sorted, symbols->count, sizeof *sorted, compare_symbol_addresses);
    TfRecord record;
    for (bool has = tf_recording_first(view->recording, &record); has;
         has = tf_recording_next(view->recording, &record)) {
        if (record.kind != TF_RECORD_WRITE) {
            continue;
        }
        TfWrite write;
        tf_recording_write(view->recording, &record, &write);
        size_t low = 0;
        size_t high = symbols->count;
        while (low < high) {    /* the last symbol at or before the address */
            size_t middle = (low + high) / 2;
            if (sorted[middle]->address <= write.address) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        if (low > 0 && write.address < sorted[low - 1]->address + sorted[low - 1]->size) {
            counts[sorted[low - 1] - (const TfSymbol *)symbols->items] += 1;
        }
    }
    return counts;
}

bool timeflow_symbols(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                      Value **result, Error *error) {
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    uint64_t *writes = timeflow_is_dos(&view) ? nullptr : count_writes(arena, &view);
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < view.info->symbols.count; i++) {
        const TfSymbol *symbol = vec_at(&view.info->symbols, i);
        Value *item = value_new_object(arena);
        protocol_set_string(item, arena, "name", symbol->name);
        protocol_set_unsigned(item, arena, "addr", symbol->address);
        protocol_set_unsigned(item, arena, "size", symbol->size);
        if (writes != nullptr) {
            protocol_set_unsigned(item, arena, "writes", writes[i]);
        }
        value_array_push(list, item);
    }
    *result = value_new_object(arena);
    protocol_set(*result, "symbols", list);
    return true;
}

static const struct {
    uint8_t flag;
    const char *name;
} FACT_NAMES[] = {
    { TF_FACT_READ, "read" },           { TF_FACT_WRITE, "write" },
    { TF_FACT_INDEX, "index" },         { TF_FACT_POINTER, "pointer" },
    { TF_FACT_CONDITION, "condition" }, { TF_FACT_LOOP, "loop" },
    { TF_FACT_PASSED, "passed" },
};

bool timeflow_facts(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error) {
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    Str only = protocol_optional_string(args, "symbol", (Str){ 0 });
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < view.info->facts.count; i++) {
        const TfFact *fact = vec_at(&view.info->facts, i);
        if (only.length > 0 && !str_equal(fact->symbol, only)) {
            continue;
        }
        Value *item = value_new_object(arena);
        protocol_set_unsigned(item, arena, "addr", fact->address);
        protocol_set_string(item, arena, "symbol", fact->symbol);
        Value *flags = value_new_array(arena);
        for (size_t f = 0; f < sizeof FACT_NAMES / sizeof FACT_NAMES[0]; f++) {
            if (fact->flags & FACT_NAMES[f].flag) {
                value_array_push(flags, value_new_string(arena,
                                                         str_from_cstr(FACT_NAMES[f].name)));
            }
        }
        protocol_set(item, "flags", flags);
        timeflow_set_place(&view, item, arena, fact->address);
        value_array_push(list, item);
    }
    *result = value_new_object(arena);
    protocol_set(*result, "facts", list);
    return true;
}
