/*
 * server/timeflow.c — the TimeFlow commands that record and ask. See timeflow.h; saving,
 * opening, the screen and the recorded program are in server/timeflow_file.c.
 *
 * The live recording lives in the DOS session's machine (dos_machine_start_flow), so it
 * lasts as long as the session: until the program is restarted or killed. Messages are
 * Portuguese without accents, as the rest of the protocol.
 */
#include "server/timeflow.h"

#include <string.h>

#include "base/file.h"
#include "base/map.h"
#include "dos/flow.h"
#include "dos/machine.h"
#include "server/protocol.h"
#include "timeflow/replay.h"

constexpr int64_t DEFAULT_LIMIT = 1000;
constexpr int64_t MAX_RING_MB = 1024;

/* ------------------------------------------------------------------ the recording */

static DosMachine *stopped_machine(Server *server, Error *error) {
    if (server->has_gdb) {
        error_set(error, "o TimeFlow ainda so grava programas DOS");
        return nullptr;
    }
    if (!server->has_dos || !server->dos.has_machine) {
        error_set(error, "nenhum programa DOS iniciado: use start antes de gravar");
        return nullptr;
    }
    return &server->dos.machine;
}

bool timeflow_view(Server *server, TimeflowView *view, Error *error) {
    if (server->has_flow_file) {
        *view = (TimeflowView){ .recording = &server->flow_file_recording,
                                .info = &server->flow_file_info,
                                .file = server->flow_file_path,
                                .screens = &server->flow_file_screens };
        return true;
    }
    if (server->has_flow_x64_recording) {
        *view = (TimeflowView){ .recording = &server->flow_x64_recording,
                                .info = &server->flow_x64_info,
                                .screens = &server->flow_x64_screens,
                                .screens_lock = &server->flow_x64_capture_lock };
        return true;
    }
    DosMachine *machine = stopped_machine(server, error);
    if (machine == nullptr) {
        return false;
    }
    const TfRecording *recording = dos_machine_flow(machine);
    if (recording == nullptr || !server->has_flow_info) {
        error_set(error, "nenhuma gravacao: use flow_start");
        return false;
    }
    *view = (TimeflowView){ .recording = recording, .info = &server->flow_info,
                            .is_recording = dos_machine_is_recording_flow(machine) };
    return true;
}

bool timeflow_is_dos(const TimeflowView *view) {
    return str_equal(view->info->machine, STR_LIT("dos"));
}

/* ------------------------------------------------------------------ the machine's code */

void timeflow_run_addresses(const TimeflowView *view, const TfRun *run, Arena *arena,
                            Vec *addresses) {
    vec_init(addresses, arena, sizeof(uint64_t));
    if (timeflow_is_dos(view)) {
        Vec decoded;
        dos_flow_run_addresses(view->recording, run, arena, &decoded);
        for (size_t i = 0; i < decoded.count; i++) {
            *(uint64_t *)vec_push(addresses) = *(uint32_t *)vec_at(&decoded, i);
        }
        return;
    }
    /* x86-64: the recorded lines give every instruction's address and size (up to the next
       instruction of the program, past the instrumentation). */
    uint64_t address = run->start;
    for (uint32_t i = 0; i < run->count; i++) {
        *(uint64_t *)vec_push(addresses) = address;
        const TfLine *line = tf_info_line_at(view->info, address);
        if (line == nullptr || line->address != address || line->size == 0) {
            break;
        }
        address += line->size;
    }
}

int64_t timeflow_index_in_run(void *context, const TfRun *run, uint64_t address) {
    const TimeflowView *view = context;
    if (timeflow_is_dos(view)) {
        return dos_flow_index_in_run((void *)view->recording, run, address);
    }
    if (address < run->start || address > run->last) {
        return -1;
    }
    uint64_t at = run->start;
    for (uint32_t i = 0; i < run->count; i++) {
        if (at == address) {
            return i;
        }
        const TfLine *line = tf_info_line_at(view->info, at);
        if (line == nullptr || line->address != at || line->size == 0) {
            return -1;
        }
        at += line->size;
    }
    return -1;
}

bool timeflow_run_ends_in_jump(const TimeflowView *view, const TfRun *run) {
    return timeflow_is_dos(view) ? dos_flow_run_ends_in_jump(view->recording, run)
                                 : tf_info_is_jump(view->info, run->last);
}

/* The instructions of a run for A x B. An x86-64 run is one block of the instrumentation,
   which ends at every jump, so a jump inside a run is one that was not taken. */
static void run_instructions(void *context, const TfRun *run, Arena *arena, Vec *instructions) {
    const TimeflowView *view = context;
    if (timeflow_is_dos(view)) {
        dos_flow_run_instructions((void *)view->recording, run, arena, instructions);
        return;
    }
    Vec addresses;
    timeflow_run_addresses(view, run, arena, &addresses);
    vec_init(instructions, arena, sizeof(TfInstruction));
    for (size_t i = 0; i < addresses.count; i++) {
        uint64_t address = *(uint64_t *)vec_at(&addresses, i);
        *(TfInstruction *)vec_push(instructions) = (TfInstruction){
            .address = address,
            .ends_block = i + 1 < addresses.count && tf_info_is_jump(view->info, address),
        };
    }
}

TfMachine timeflow_machine(const TimeflowView *view) {
    return (TfMachine){ .index_in_run = timeflow_index_in_run, .decode = run_instructions,
                        .context = (void *)view };
}

Value *timeflow_status_of(Arena *arena, const TimeflowView *view) {
    Value *status = value_new_object(arena);
    const TfRecording *recording = view->recording;
    protocol_set_bool(status, arena, "recording", view->is_recording);
    protocol_set_unsigned(status, arena, "base_tick", recording->base_tick);
    protocol_set_unsigned(status, arena, "now_tick", recording->now_tick);
    protocol_set_unsigned(status, arena, "runs", recording->run_count + recording->has_open);
    protocol_set_unsigned(status, arena, "writes", recording->write_count);
    protocol_set_unsigned(status, arena, "dropped_runs", recording->dropped_runs);
    protocol_set_unsigned(status, arena, "dropped_writes", recording->dropped_writes);
    protocol_set_unsigned(status, arena, "used", tf_recording_used(recording));
    protocol_set_unsigned(status, arena, "ring", view->info->ring);
    if (view->file.length > 0) {
        protocol_set_string(status, arena, "file", view->file);
    }
    protocol_set_string(status, arena, "machine", view->info->machine);
    protocol_set_string(status, arena, "program", view->info->program);
    protocol_set_string(status, arena, "root", view->info->root);
    protocol_set_unsigned(status, arena, "memory_start", recording->memory_start);
    protocol_set_unsigned(status, arena, "memory_size", recording->memory_size);
    timeflow_set_frame_info(status, arena, view);
    return status;
}

/* The status of the live recording, or {recording: false} when there is none. */
static Value *live_status(Server *server, Arena *arena, DosMachine *machine) {
    TimeflowView view;
    Error ignored;
    if (dos_machine_flow(machine) == nullptr || !timeflow_view(server, &view, &ignored)) {
        Value *status = value_new_object(arena);
        protocol_set_bool(status, arena, "recording", false);
        return status;
    }
    return timeflow_status_of(arena, &view);
}

const TfIndex *timeflow_index(Server *server, const TimeflowView *view) {
    if (!tf_index_is_current(&server->flow_index, view->recording)) {
        tf_index_build(&server->flow_index, view->recording);
    }
    return &server->flow_index;
}

void timeflow_close_file(Server *server) {
    tf_index_free(&server->flow_index);
    tf_compare_free(&server->flow_compare);
    if (server->has_flow_file) {
        tf_recording_free(&server->flow_file_recording);
        tf_screens_free(&server->flow_file_screens);
        arena_free(&server->flow_file_arena);
        server->has_flow_file = false;
    }
}

bool timeflow_start(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error) {
    bool has_size;
    int64_t megabytes = (int64_t)(DOS_FLOW_DEFAULT_JOURNAL >> 20);
    if (!protocol_optional_integer(args, "ring_mb", &has_size, &megabytes, error)) {
        return false;
    }
    if (megabytes < 1 || megabytes > MAX_RING_MB) {
        error_set(error, "tamanho do anel invalido: de 1 a %lld MB", (long long)MAX_RING_MB);
        return false;
    }
    DosMachine *machine = stopped_machine(server, error);
    if (machine == nullptr) {
        return false;
    }
    timeflow_close_file(server);
    timeflow_x64_close(server);
    tf_index_free(&server->flow_index);
    dos_machine_start_flow(machine, (size_t)megabytes << 20);
    timeflow_build_info(server, dos_machine_flow(machine)->journal_size);
    *result = live_status(server, arena, machine);
    return true;
}

bool timeflow_stop(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                   Value **result, Error *error) {
    DosMachine *machine = stopped_machine(server, error);
    if (machine == nullptr) {
        return false;
    }
    dos_machine_stop_flow(machine);
    *result = live_status(server, arena, machine);
    return true;
}

bool timeflow_status(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                     Value **result, Error *error) {
    if (server->has_flow_file || server->has_flow_x64_recording) {
        TimeflowView view;
        if (!timeflow_view(server, &view, error)) {
            return false;
        }
        *result = timeflow_status_of(arena, &view);
        return true;
    }
    DosMachine *machine = stopped_machine(server, error);
    if (machine == nullptr) {
        return false;
    }
    *result = live_status(server, arena, machine);
    return true;
}

/* ------------------------------------------------------------------ arguments */

static bool optional_tick(const Value *args, const char *name, uint64_t fallback,
                          uint64_t *tick, Error *error) {
    bool is_set;
    int64_t value = 0;
    if (!protocol_optional_integer(args, name, &is_set, &value, error)) {
        return false;
    }
    if (is_set && value < 0) {
        error_set(error, "'%s' nao pode ser negativo", name);
        return false;
    }
    *tick = is_set ? (uint64_t)value : fallback;
    return true;
}

bool timeflow_covered_tick(const TfRecording *recording, const Value *args, uint64_t *tick,
                           Error *error) {
    if (!optional_tick(args, "tick", recording->now_tick, tick, error)) {
        return false;
    }
    if (!tf_replay_covers(recording, *tick)) {
        error_set(error, "tick %llu fora da gravacao (de %llu a %llu)",
                  (unsigned long long)*tick, (unsigned long long)recording->base_tick,
                  (unsigned long long)recording->now_tick);
        return false;
    }
    return true;
}

bool timeflow_limit_of(const Value *args, size_t *limit, Error *error) {
    bool is_set;
    int64_t value = DEFAULT_LIMIT;
    if (!protocol_optional_integer(args, "limit", &is_set, &value, error)) {
        return false;
    }
    *limit = value > 0 ? (size_t)value : 0;
    return true;
}

/* The memory a question is about: a symbol (its recorded size unless "size" says
   otherwise) or an address ("size" or 1 byte), inside the program's memory (on DOS the
   1 MiB; the palette after it is only for the screen). */
bool timeflow_memory_range(const TimeflowView *view, const Value *args, uint64_t *address,
                           size_t *size, Error *error) {
    Str name = protocol_optional_string(args, "symbol", (Str){ 0 });
    uint64_t known_size = 1;
    if (name.length > 0) {
        const TfSymbol *symbol = tf_info_symbol(view->info, name);
        if (symbol == nullptr) {
            error_set(error, "simbolo %.*s nao encontrado", STR_PRINT(name));
            return false;
        }
        *address = symbol->address;
        known_size = symbol->size;
    } else {
        int64_t value;
        if (!protocol_integer(args, "addr", &value, error)) {
            return false;
        }
        *address = str_equal(view->info->machine, STR_LIT("dos")) ? (uint32_t)value
                                                                  : (uint64_t)value;
    }
    bool has_size;
    int64_t asked = (int64_t)known_size;
    if (!protocol_optional_integer(args, "size", &has_size, &asked, error)) {
        return false;
    }
    if (asked < 1 || (size_t)asked > TF_VALUE_MAX) {
        error_set(error, "tamanho invalido: de 1 a %zu bytes", TF_VALUE_MAX);
        return false;
    }
    *size = (size_t)asked;
    bool is_dos = str_equal(view->info->machine, STR_LIT("dos"));
    uint64_t start = is_dos ? 0 : view->recording->memory_start;
    uint64_t end = is_dos ? DOS_MEMORY_SIZE : start + view->recording->memory_size;
    if (*address < start || *address + *size > end) {
        error_set(error, "endereco fora da memoria gravada");
        return false;
    }
    return true;
}

bool timeflow_code_address(const TimeflowView *view, const Value *args, uint64_t *address,
                           Error *error) {
    Str name = protocol_optional_string(args, "symbol", (Str){ 0 });
    if (name.length > 0) {
        const TfSymbol *symbol = tf_info_symbol(view->info, name);
        if (symbol == nullptr) {
            error_set(error, "simbolo %.*s nao encontrado", STR_PRINT(name));
            return false;
        }
        *address = symbol->address;
        return true;
    }
    int64_t value;
    if (!protocol_integer(args, "addr", &value, error)) {
        return false;
    }
    *address = timeflow_is_dos(view) ? (uint32_t)value : (uint64_t)value;
    return true;
}

/* ------------------------------------------------------------------ places in the code */

void timeflow_set_place(const TimeflowView *view, Value *object, Arena *arena,
                        uint64_t address) {
    const TfLine *line = tf_info_line_at(view->info, address);
    if (line == nullptr) {
        protocol_set_null(object, arena, "file");
        protocol_set_null(object, arena, "line");
        protocol_set_string(object, arena, "src", STR_LIT(""));
        protocol_set_string(object, arena, "text", STR_LIT(""));
        return;
    }
    Str file = ((const TfSource *)vec_at(&view->info->sources, line->source))->path;
    protocol_set_string(object, arena, "file", file);
    protocol_set_integer(object, arena, "line", line->line);
    protocol_set_string(object, arena, "src", str_format(arena, "%.*s:%d",
                                                         STR_PRINT(file_name_of(file)),
                                                         line->line));
    protocol_set_string(object, arena, "text", line->text);
}

Value *timeflow_run_value(const TimeflowView *view, Arena *arena, const TfRun *run) {
    Value *entry = value_new_object(arena);
    protocol_set_unsigned(entry, arena, "tick", run->tick);
    protocol_set_unsigned(entry, arena, "count", run->count);
    protocol_set_unsigned(entry, arena, "start", run->start);
    protocol_set_unsigned(entry, arena, "last", run->last);
    timeflow_set_place(view, entry, arena, run->start);
    const TfLine *last_line = tf_info_line_at(view->info, run->last);
    if (last_line != nullptr) {
        protocol_set_integer(entry, arena, "last_line", last_line->line);
    } else {
        protocol_set_null(entry, arena, "last_line");
    }
    return entry;
}

bool timeflow_range_of(const TfRecording *recording, const Value *args, uint64_t *from,
                     uint64_t *to, Error *error) {
    return optional_tick(args, "from", recording->base_tick, from, error)
           && optional_tick(args, "to", recording->now_tick, to, error);
}

bool timeflow_runs(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error) {
    TimeflowView view;
    uint64_t from;
    uint64_t to;
    size_t limit;
    if (!timeflow_view(server, &view, error)
        || !timeflow_range_of(view.recording, args, &from, &to, error)
        || !timeflow_limit_of(args, &limit, error)) {
        return false;
    }
    Vec runs;
    bool is_truncated = tf_replay_runs(view.recording, arena, from, to, limit, &runs);
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < runs.count; i++) {
        value_array_push(list, timeflow_run_value(&view, arena, vec_at(&runs, i)));
    }
    *result = value_new_object(arena);
    protocol_set(*result, "runs", list);
    protocol_set_bool(*result, arena, "truncated", is_truncated);
    return true;
}

/* How many times each source line ran: runs with the same shape are decoded once. */
typedef struct {
    TfRun run;
    uint64_t count;
} RunShape;

typedef struct {
    const TfLine *line;
    uint64_t count;
} LineHits;

bool timeflow_hits(Server *server, Arena *arena, const Value *args, Value **result,
                   Error *error) {
    TimeflowView view;
    uint64_t from;
    uint64_t to;
    if (!timeflow_view(server, &view, error)
        || !timeflow_range_of(view.recording, args, &from, &to, error)) {
        return false;
    }
    Vec runs;
    (void)tf_replay_runs(view.recording, arena, from, to, 0, &runs);
    Map shapes;
    map_init(&shapes, arena);
    for (size_t i = 0; i < runs.count; i++) {
        const TfRun *run = vec_at(&runs, i);
        Str key = str_format(arena, "%u:%llu:%llu:%u", run->segment,
                             (unsigned long long)run->start, (unsigned long long)run->last,
                             run->count);
        RunShape *shape = map_get(&shapes, key);
        if (shape == nullptr) {
            shape = arena_alloc(arena, sizeof *shape);
            *shape = (RunShape){ .run = *run };
            map_put(&shapes, key, shape);
        }
        shape->count += 1;
    }

    Map lines;
    map_init(&lines, arena);
    for (size_t s = 0; s < shapes.entries.count; s++) {
        const RunShape *shape = ((const MapEntry *)vec_at(&shapes.entries, s))->value;
        Vec addresses;
        timeflow_run_addresses(&view, &shape->run, arena, &addresses);
        for (size_t a = 0; a < addresses.count; a++) {
            const TfLine *line = tf_info_line_at(view.info, *(uint64_t *)vec_at(&addresses, a));
            if (line == nullptr) {
                continue;
            }
            Str key = str_format(arena, "%u\n%d", line->source, line->line);
            LineHits *hits = map_get(&lines, key);
            if (hits == nullptr) {
                hits = arena_alloc(arena, sizeof *hits);
                *hits = (LineHits){ .line = line };
                map_put(&lines, key, hits);
            }
            hits->count += shape->count;
        }
    }
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < lines.entries.count; i++) {
        const LineHits *hits = ((const MapEntry *)vec_at(&lines.entries, i))->value;
        const TfSource *source = vec_at(&view.info->sources, hits->line->source);
        Value *item = value_new_object(arena);
        protocol_set_string(item, arena, "file", source->path);
        protocol_set_integer(item, arena, "line", hits->line->line);
        protocol_set_unsigned(item, arena, "count", hits->count);
        value_array_push(list, item);
    }
    *result = value_new_object(arena);
    protocol_set(*result, "lines", list);
    return true;
}

bool timeflow_line_address(const TimeflowView *view, Arena *arena, Str file, int64_t line,
                           uint64_t *address, Error *error) {
    /* a label's line has no instruction: the next line that has one (a few lines down) */
    for (int64_t at = line; at < line + LINE_ADDRESS_LOOKAHEAD; at++) {
        Vec found = tf_info_addresses_for(view->info, arena, file, (int)at);
        if (found.count > 0) {
            *address = *(uint64_t *)vec_at(&found, 0);
            return true;
        }
    }
    error_set(error, "nenhuma instrucao em %.*s:%lld", STR_PRINT(file_name_of(file)),
              (long long)line);
    return false;
}

bool timeflow_frames(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error) {
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    Str file = protocol_optional_string(args, "file", (Str){ 0 });
    uint64_t address;
    if (file.length > 0) {
        int64_t line;
        if (!protocol_integer(args, "line", &line, error)
            || !timeflow_line_address(&view, arena, file, line, &address, error)) {
            return false;
        }
    } else if (!timeflow_code_address(&view, args, &address, error)) {
        return false;
    }
    Vec ticks;
    tf_replay_passes(view.recording, arena, address, timeflow_index_in_run, &view, &ticks);
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < ticks.count; i++) {
        value_array_push(list, value_new_unsigned(arena, *(uint64_t *)vec_at(&ticks, i)));
    }
    *result = value_new_object(arena);
    protocol_set_unsigned(*result, arena, "addr", address);
    protocol_set(*result, "ticks", list);
    return true;
}

/* ------------------------------------------------------------------ values and writes */

static Str hex_at(Arena *arena, const TfIndex *index, uint64_t tick, uint64_t address,
                  size_t size) {
    uint8_t *bytes = arena_alloc(arena, size);
    if (!tf_index_memory(index, tick, address, size, bytes)) {
        return STR_LIT("");
    }
    return protocol_hex(arena, (Str){ (const char *)bytes, size });
}

bool timeflow_value(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error) {
    TimeflowView view;
    uint64_t address;
    size_t size;
    uint64_t tick;
    if (!timeflow_view(server, &view, error)
        || !timeflow_memory_range(&view, args, &address, &size, error)
        || !timeflow_covered_tick(view.recording, args, &tick, error)) {
        return false;
    }
    Str hex = hex_at(arena, timeflow_index(server, &view), tick, address, size);
    if (hex.length == 0) {
        error_set(error, "endereco fora da memoria gravada");
        return false;
    }
    *result = value_new_object(arena);
    protocol_set_unsigned(*result, arena, "addr", address);
    protocol_set_unsigned(*result, arena, "size", size);
    protocol_set_unsigned(*result, arena, "tick", tick);
    protocol_set_string(*result, arena, "hex", hex);
    return true;
}

const char *timeflow_origin_name(TfOrigin origin) {
    switch (origin) {
    case TF_ORIGIN_PROGRAM: return "program";
    case TF_ORIGIN_SYSTEM: return "system";
    case TF_ORIGIN_OUTSIDE: return "outside";
    default: return "debugger";
    }
}

Value *timeflow_write_value(const TimeflowView *view, Arena *arena, const TfWrite *write) {
    Value *entry = value_new_object(arena);
    protocol_set_unsigned(entry, arena, "tick", write->tick);
    protocol_set_unsigned(entry, arena, "at", write->at);
    protocol_set_unsigned(entry, arena, "addr", write->address);
    protocol_set_unsigned(entry, arena, "size", write->size);
    protocol_set_string(entry, arena, "origin",
                        str_from_cstr(timeflow_origin_name(write->origin)));
    size_t shown = write->size < 64 ? write->size : 64;
    char *bytes = arena_alloc(arena, shown + 1);
    tf_recording_read(view->recording, write->data, bytes, shown);
    protocol_set_string(entry, arena, "hex", protocol_hex(arena, (Str){ bytes, shown }));
    timeflow_set_place(view, entry, arena, write->at);
    return entry;
}

bool timeflow_last_write(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error) {
    TimeflowView view;
    uint64_t address;
    size_t size;
    uint64_t tick;
    if (!timeflow_view(server, &view, error)
        || !timeflow_memory_range(&view, args, &address, &size, error)
        || !timeflow_covered_tick(view.recording, args, &tick, error)) {
        return false;
    }
    const TfRecording *recording = view.recording;
    const TfIndex *index = timeflow_index(server, &view);
    TfWrite write;
    if (!tf_index_last_write(index, tick, address, size, &write)) {
        *result = value_new_object(arena);
        protocol_set_bool(*result, arena, "found", false);
        protocol_set_unsigned(*result, arena, "since", recording->base_tick);
        timeflow_outside_explain(&view, index, arena, address, size, tick, *result);
        return true;
    }
    *result = timeflow_write_value(&view, arena, &write);
    protocol_set_bool(*result, arena, "found", true);
    /* The asked range just before and just after that write. */
    bool has_before = tf_replay_covers(recording, write.tick);
    protocol_set_string(*result, arena, "old_hex",
                        has_before ? hex_at(arena, index, write.tick, address, size)
                                   : STR_LIT(""));
    protocol_set_string(*result, arena, "new_hex",
                        hex_at(arena, index, write.tick + 1, address, size));
    timeflow_outside_explain(&view, index, arena, address, size, tick, *result);
    return true;
}

bool timeflow_writes(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error) {
    TimeflowView view;
    uint64_t from;
    uint64_t to;
    size_t limit;
    if (!timeflow_view(server, &view, error)
        || !timeflow_range_of(view.recording, args, &from, &to, error)
        || !timeflow_limit_of(args, &limit, error)) {
        return false;
    }
    Vec writes;
    bool is_truncated = tf_replay_writes(view.recording, arena, from, to, limit, &writes);
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < writes.count; i++) {
        value_array_push(list, timeflow_write_value(&view, arena, vec_at(&writes, i)));
    }
    *result = value_new_object(arena);
    protocol_set(*result, "writes", list);
    protocol_set_bool(*result, arena, "truncated", is_truncated);
    return true;
}
