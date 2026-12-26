/*
 * gdb/session.c — the debugging session on top of gdb/client. See session.h.
 */
#include "gdb/session.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "analysis/check.h"
#include "analysis/program.h"
#include "base/file.h"

constexpr double COMMAND_TIMEOUT = 30.0;
constexpr int STEP_LINE_LIMIT = 20000;

/* ------------------------------------------------------------------ talking to gdb */

/* Sends an MI command written printf style and waits for its answer. */
[[gnu::format(gnu_printf, 6, 7)]]
static bool send(GdbSession *session, Arena *arena, double timeout, MiRecord *answer,
                 Error *error, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    char buffer[2048];
    int length = vsnprintf(buffer, sizeof buffer, format, arguments);
    va_end(arguments);
    if (length < 0 || length >= (int)sizeof buffer) {
        error_set(error, "comando longo demais para o gdb");
        return false;
    }
    Str command = str_copy(arena, (Str){ buffer, (size_t)length });
    MiRecord ignored;
    return gdb_client_command(&session->client, arena, command, timeout,
                              answer != nullptr ? answer : &ignored, error);
}

static bool number_of(Str text, uint64_t *value) {
    return text.length > 0 && mi_number(text, value);
}

/* exit-code comes in octal ("011" is 9; "1" too is octal). */
static int64_t exit_code_of(Str text) {
    uint64_t value = 0;
    bool is_octal = text.length > 0;
    for (size_t i = 0; i < text.length && is_octal; i++) {
        is_octal = text.data[i] >= '0' && text.data[i] <= '7';
        value = value * 8 + (uint64_t)(text.data[i] - '0');
    }
    if (is_octal) {
        return (int64_t)value;
    }
    return number_of(text, &value) ? (int64_t)value : 0;
}

/* ------------------------------------------------------------------ events */

static void add_library(GdbSession *session, const MiRecord *record) {
    Arena *arena = &session->event_arena;
    GdbLibrary *library = vec_push(&session->libraries);
    Str path = mi_string(record->data, "target-name");
    if (path.length == 0) {
        path = mi_string(record->data, "id");
    }
    library->path = str_copy(arena, path.length > 0 ? path : STR_LIT("?"));
    vec_init(&library->ranges, arena, sizeof(GdbRange));
    const Value *ranges = mi_member(record->data, "ranges");
    for (size_t i = 0; ranges != nullptr && ranges->kind == VALUE_ARRAY && i < ranges->items.count;
         i++) {
        const Value *range = value_array_at(ranges, i);
        uint64_t from;
        uint64_t to;
        if (number_of(mi_string(range, "from"), &from) && number_of(mi_string(range, "to"), &to)) {
            *(GdbRange *)vec_push(&library->ranges) = (GdbRange){ from, to };
        }
    }
}

/* gdb's reader thread: keeps libraries, output, state and pid, then passes the record on. */
static void on_record(void *context, const MiRecord *record) {
    GdbSession *session = context;
    mutex_lock(&session->lock);
    if (record->kind == MI_NOTIFY && str_equal(record->class_name, STR_LIT("library-loaded"))) {
        add_library(session, record);
    } else if (record->kind == MI_TARGET) {
        str_builder_append(&session->output, record->text);
    } else if (record->kind == MI_EXEC && str_equal(record->class_name, STR_LIT("running"))) {
        session->state = GDB_STATE_RUNNING;
    } else if (record->kind == MI_NOTIFY
               && str_equal(record->class_name, STR_LIT("thread-group-started"))) {
        uint64_t pid;
        if (number_of(mi_string(record->data, "pid"), &pid)) {
            session->pid = (uint32_t)pid;
            session->has_pid = true;
        }
    }
    GdbEventListener listener = session->listener;
    void *listener_context = session->listener_context;
    mutex_unlock(&session->lock);
    if (listener != nullptr) {
        listener(listener_context, record);
    }
}

static void set_state(GdbSession *session, GdbState state) {
    mutex_lock(&session->lock);
    session->state = state;
    mutex_unlock(&session->lock);
}

GdbState gdb_session_state(GdbSession *session) {
    mutex_lock(&session->lock);
    GdbState state = session->state;
    mutex_unlock(&session->lock);
    return state;
}

void gdb_session_set_listener(GdbSession *session, GdbEventListener listener, void *context) {
    mutex_lock(&session->lock);
    session->listener = listener;
    session->listener_context = context;
    mutex_unlock(&session->lock);
}

Str gdb_session_output(GdbSession *session, Arena *arena) {
    mutex_lock(&session->lock);
    Str text = str_copy(arena, str_builder_result(&session->output));
    mutex_unlock(&session->lock);
    return text;
}

static GdbLibrary copy_library(Arena *arena, const GdbLibrary *library) {
    GdbLibrary copy = { .path = str_copy(arena, library->path) };
    vec_init(&copy.ranges, arena, sizeof(GdbRange));
    for (size_t i = 0; i < library->ranges.count; i++) {
        *(GdbRange *)vec_push(&copy.ranges) = *(GdbRange *)vec_at(&library->ranges, i);
    }
    return copy;
}

Vec gdb_session_libraries(GdbSession *session, Arena *arena) {
    Vec libraries;
    vec_init(&libraries, arena, sizeof(GdbLibrary));
    mutex_lock(&session->lock);
    for (size_t i = 0; i < session->libraries.count; i++) {
        *(GdbLibrary *)vec_push(&libraries) = copy_library(arena, vec_at(&session->libraries, i));
    }
    mutex_unlock(&session->lock);
    return libraries;
}

bool gdb_session_library_of(GdbSession *session, Arena *arena, uint64_t address,
                            GdbLibrary *library) {
    bool found = false;
    mutex_lock(&session->lock);
    for (size_t i = 0; i < session->libraries.count && !found; i++) {
        const GdbLibrary *candidate = vec_at(&session->libraries, i);
        for (size_t r = 0; r < candidate->ranges.count && !found; r++) {
            const GdbRange *range = vec_at(&candidate->ranges, r);
            if (range->from <= address && address < range->to) {
                *library = copy_library(arena, candidate);
                found = true;
            }
        }
    }
    mutex_unlock(&session->lock);
    return found;
}

/* ------------------------------------------------------------------ stops */

bool gdb_stop_exited(const GdbStop *stop) {
    return str_starts_with(stop->reason, STR_LIT("exited"));
}

bool gdb_stop_crashed(const GdbStop *stop) {
    static const Str crashes[] = { { "SIGSEGV", 7 }, { "SIGILL", 6 }, { "SIGFPE", 6 },
                                   { "SIGBUS", 6 }, { "SIGABRT", 7 } };
    if (!str_equal(stop->reason, STR_LIT("signal-received"))) {
        return false;
    }
    for (size_t i = 0; i < sizeof crashes / sizeof crashes[0]; i++) {
        if (str_equal(stop->signal, crashes[i])) {
            return true;
        }
    }
    return false;
}

static GdbStop copy_stop(Arena *arena, const GdbStop *stop) {
    GdbStop copy = *stop;
    copy.reason = str_copy(arena, stop->reason);
    copy.signal = str_copy(arena, stop->signal);
    copy.meaning = str_copy(arena, stop->meaning);
    copy.function = str_copy(arena, stop->function);
    copy.breakpoint = str_copy(arena, stop->breakpoint);
    copy.raw = value_copy(arena, stop->raw);
    return copy;
}

static void remember_stop(GdbSession *session, const GdbStop *stop) {
    session->last_stop = copy_stop(&session->arena, stop);
    session->has_last_stop = true;
}

bool gdb_session_last_stop(const GdbSession *session, GdbStop *stop) {
    if (session->has_last_stop) {
        *stop = session->last_stop;
    }
    return session->has_last_stop;
}

static void stop_from(GdbSession *session, Arena *arena, const MiRecord *record, bool has_record,
                      GdbStop *stop) {
    *stop = (GdbStop){ .raw = value_new_object(arena) };
    if (!has_record) {
        stop->reason = STR_LIT("timeout");
        return;
    }
    if (record->kind == MI_EXIT) {
        set_state(session, GDB_STATE_EXITED);
        stop->reason = STR_LIT("gdb-exited");
        return;
    }
    const Value *data = record->data;
    const Value *frame = mi_member(data, "frame");
    Str reason = mi_string(data, "reason");
    stop->reason = reason.length > 0 ? reason : STR_LIT("unknown");
    stop->signal = mi_string(data, "signal-name");
    stop->meaning = mi_string(data, "signal-meaning");
    stop->has_address = number_of(mi_string(frame, "addr"), &stop->address);
    stop->function = mi_string(frame, "func");
    if (gdb_stop_exited(stop)) {
        Str code = mi_string(data, "exit-code");
        stop->has_exit_code = true;
        stop->exit_code = exit_code_of(code.length > 0 ? code : STR_LIT("0"));
    }
    stop->breakpoint = mi_string(data, "bkptno");
    stop->raw = record->data;
    set_state(session, gdb_stop_exited(stop) ? GDB_STATE_EXITED : GDB_STATE_STOPPED);
    remember_stop(session, stop);
}

static bool is_stopped_record(void *context, const MiRecord *record) {
    (void)context;
    return record->kind == MI_EXEC && str_equal(record->class_name, STR_LIT("stopped"));
}

void gdb_session_wait_stop(GdbSession *session, Arena *arena, double timeout, GdbStop *stop) {
    MiRecord record;
    bool has_record = gdb_client_wait_event(&session->client, arena, is_stopped_record, nullptr,
                                            timeout, &record);
    stop_from(session, arena, &record, has_record, stop);
}

/* ------------------------------------------------------------------ opening and closing */

static bool load_project(GdbSession *session, Error *error) {
    Vec units;
    NasmProjectSources sources = project_sources(session->project, (Str){ 0 });
    if (!nasm_load_units(&session->arena, &sources, &units, error)) {
        return false;
    }
    session->table_count = units.count;
    session->tables = arena_alloc(&session->arena, (units.count + 1) * sizeof(NasmSymbolTable));
    for (size_t i = 0; i < units.count; i++) {
        if (!nasm_load_unit(&session->arena, vec_at(&units, i), &session->tables[i], error)) {
            return false;
        }
    }
    session->source_map = arena_alloc(&session->arena, sizeof(GdbSourceMap));
    return gdb_srcmap_build(&session->arena, session->tables, session->table_count,
                            session->source_map, error);
}

static bool load_program(GdbSession *session, const GdbSessionOptions *options, Error *error) {
    Arena *arena = &session->arena;
    static const char *const settings[] = {
        /* mi-async: with the program running gdb still reads commands (-exec-interrupt,
           kill); without it the UI's Pause and Stop did nothing until the program stopped. */
        "-gdb-set mi-async on", "-gdb-set disassembly-flavor intel", "-gdb-set print pretty off",
        "-gdb-set confirm off", "-gdb-set pagination off", "-gdb-set width 0",
    };
    for (size_t i = 0; i < sizeof settings / sizeof settings[0]; i++) {
        Error ignored;
        (void)send(session, arena, COMMAND_TIMEOUT, nullptr, &ignored, "%s", settings[i]);
    }
    if (session->new_console) {
        /* The program's own console: its stdin and stdout are not gdb's pipes (a scanf
           read the MI commands, and its output mixed with gdb's). */
        if (!send(session, arena, COMMAND_TIMEOUT, nullptr, error, "-gdb-set new-console on")) {
            return false;
        }
    }
    Str program = mi_quote(arena, session->program);
    Str folder = mi_quote(arena, session->working_directory);
    if (!send(session, arena, COMMAND_TIMEOUT, nullptr, error, "-file-exec-and-symbols %.*s",
              STR_PRINT(program))
        || !send(session, arena, COMMAND_TIMEOUT, nullptr, error, "-environment-cd %.*s",
                 STR_PRINT(folder))) {
        return false;
    }
    if (options->arguments.count > 0) {
        StrBuilder line;
        str_builder_init(&line, arena);
        str_builder_append(&line, STR_LIT("-exec-arguments"));
        for (size_t i = 0; i < options->arguments.count; i++) {
            str_builder_append_char(&line, ' ');
            str_builder_append(&line, mi_quote(arena, *(Str *)vec_at(&options->arguments, i)));
        }
        MiRecord answer;
        if (!gdb_client_command(&session->client, arena, str_builder_result(&line),
                                COMMAND_TIMEOUT, &answer, error)) {
            return false;
        }
    }
    return true;
}

bool gdb_session_open(GdbSession *session, const GdbSessionOptions *options, Error *error) {
    *session = (GdbSession){ .project = options->project, .new_console = options->new_console };
    arena_init(&session->arena, 1 << 20);
    arena_init(&session->event_arena, 64 * 1024);
    mutex_init(&session->lock);
    vec_init(&session->libraries, &session->event_arena, sizeof(GdbLibrary));
    str_builder_init(&session->output, &session->event_arena);
    vec_init(&session->pending_breaks, &session->arena, sizeof(GdbPendingBreak));
    Arena *arena = &session->arena;
    session->program = file_full_path(arena, options->program);
    session->has_stamp = file_stamp(session->program, &session->stamp);
    session->working_directory = options->working_directory.length > 0
                                     ? file_full_path(arena, options->working_directory)
                                     : file_folder_of(session->program);
    session->console_host = str_copy(arena, options->console_host);

    Str gdb;
    if (!gdb_find(arena, options->gdb, &gdb)) {
        error_set(error, "gdb nao encontrado (instale ou defina ASMDBG_GDB)");
        arena_free(&session->event_arena);
        arena_free(&session->arena);
        return false;
    }
    if (!gdb_client_start(&session->client, gdb, session->working_directory,
                          options->environment, options->environment_count, error)) {
        arena_free(&session->event_arena);
        arena_free(&session->arena);
        return false;
    }
    gdb_client_set_listener(&session->client, on_record, session);
    if (!load_program(session, options, error)
        || (session->project != nullptr && !load_project(session, error))) {
        gdb_session_close(session);
        return false;
    }
    return true;
}

static void release_console_holder(GdbSession *session) {
    if (session->has_console_holder) {
        process_kill(&session->console_holder);     /* Stop/Restart: the old console closes */
        process_close(&session->console_holder);
        session->has_console_holder = false;
    }
}

void gdb_session_close(GdbSession *session) {
    release_console_holder(session);
    gdb_client_close(&session->client);
    arena_free(&session->event_arena);
    arena_free(&session->arena);
}

bool gdb_session_program_changed(const GdbSession *session) {
    FileStamp now;
    bool exists = file_stamp(session->program, &now);
    if (exists != session->has_stamp) {
        return true;
    }
    return exists && (now.write_time != session->stamp.write_time
                      || now.size != session->stamp.size);
}

/* ------------------------------------------------------------------ symbols and the map */

bool gdb_session_symbol_address(GdbSession *session, Arena *arena, Str name, uint64_t *address) {
    Str expression = str_format(arena, "(unsigned long long)&'%.*s'", STR_PRINT(name));
    Str quoted = mi_quote(arena, expression);
    MiRecord answer;
    Error error;
    return send(session, arena, 10.0, &answer, &error, "-data-evaluate-expression %.*s",
                STR_PRINT(quoted))
           && number_of(mi_string(answer.data, "value"), address);
}

typedef struct {
    GdbSession *session;
    Arena *arena;
} SessionCall;

static bool address_of_symbol(void *context, Str name, uint64_t *address) {
    SessionCall *call = context;
    return gdb_session_symbol_address(call->session, call->arena, name, address);
}

static bool read_program_memory(void *context, uint64_t address, size_t size, uint8_t *bytes) {
    SessionCall *call = context;
    Str read;
    if (!gdb_session_read_memory(call->session, call->arena, address, size, &read)
        || read.length < size) {
        return false;
    }
    memcpy(bytes, read.data, size);
    return true;
}

void gdb_session_resolve_map(GdbSession *session, Arena *arena) {
    if (session->source_map == nullptr) {
        return;
    }
    SessionCall call = { session, arena };
    gdb_srcmap_resolve(session->source_map, address_of_symbol, &call);
    nasm_srcmap_verify(&session->source_map->map, read_program_memory, &call);
}

const NasmSourceLine *gdb_session_asm_line(const GdbSession *session, uint64_t address) {
    return session->source_map != nullptr ? nasm_srcmap_lookup(&session->source_map->map, address)
                                          : nullptr;
}

/* ------------------------------------------------------------------ the console holder */

/* Stopped at main: attaches asmdbg-console-host to the program's console before the program
   runs, so the console does not close when the program exits (it shows the exit code and
   waits for a key). */
static void hold_console(GdbSession *session, Arena *arena) {
    mutex_lock(&session->lock);
    bool has_pid = session->has_pid;
    uint32_t pid = session->pid;
    mutex_unlock(&session->lock);
    if (!session->new_console || !has_pid || session->has_console_holder
        || session->console_host.length == 0) {
        return;
    }
    Str arguments[] = { STR_LIT("attach"), str_format(arena, "%u", pid) };
    ProcessCommand command = { .program = session->console_host, .arguments = arguments,
                               .argument_count = 2 };
    Error error;
    if (!process_start(&command, &session->console_holder, &error)) {
        return;
    }
    char buffer[64];
    size_t length = 0;
    while (length < sizeof buffer - 1) {
        size_t count;
        if (!process_read(&session->console_holder, buffer + length, 1, &count, &error)
            || count == 0 || buffer[length] == '\n') {
            break;
        }
        length += count;
    }
    session->has_console_holder = true;
    if (!str_equal(str_trim((Str){ buffer, length }), STR_LIT("ready"))) {
        release_console_holder(session);
    }
}

/* ------------------------------------------------------------------ breakpoints */

static Str breakpoint_number(Arena *arena, const MiRecord *answer) {
    Str number = mi_string(mi_member(answer->data, "bkpt"), "number");
    return number.length > 0 ? str_copy(arena, number) : STR_LIT("?");
}

static Str break_options(Arena *arena, bool temporary, Str condition) {
    Str quoted = condition.length > 0 ? mi_quote(arena, condition) : (Str){ 0 };
    return str_format(arena, "%s%s%.*s%s", temporary ? "-t " : "", condition.length > 0 ? "-c " : "",
                      STR_PRINT(quoted), condition.length > 0 ? " " : "");
}

static bool asm_break(GdbSession *session, Arena *arena, Str file, int line, bool temporary,
                      Str condition, Str *number, Error *error) {
    Vec addresses = nasm_srcmap_addresses_for(arena, &session->source_map->map, file, line);
    Str name = file_name_of(file);
    if (addresses.count == 0) {
        if (nasm_srcmap_is_mismatched_line(&session->source_map->map, file, line)) {
            error_set(error, "%.*s:%d: o executavel nao corresponde ao fonte (alterado depois do "
                             "build?); recompile para usar breakpoints neste trecho",
                      STR_PRINT(name), line);
        } else {
            error_set(error, "nenhuma instrucao em %.*s:%d", STR_PRINT(name), line);
        }
        return false;
    }
    Str options = break_options(arena, temporary, condition);
    StrBuilder numbers;
    str_builder_init(&numbers, arena);
    for (size_t i = 0; i < addresses.count; i++) {
        MiRecord answer;
        if (!send(session, arena, COMMAND_TIMEOUT, &answer, error, "-break-insert %.*s*0x%llx",
                  STR_PRINT(options), (unsigned long long)*(uint64_t *)vec_at(&addresses, i))) {
            return false;
        }
        if (i > 0) {
            str_builder_append_char(&numbers, ',');
        }
        str_builder_append(&numbers, breakpoint_number(arena, &answer));
    }
    *number = str_builder_result(&numbers);
    return true;
}

static bool ends_with_ignoring_case(Str text, Str suffix) {
    if (text.length < suffix.length) {
        return false;
    }
    for (size_t i = 0; i < suffix.length; i++) {
        char c = text.data[text.length - suffix.length + i];
        if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != suffix.data[i]) {
            return false;
        }
    }
    return true;
}

/* "path.asm:12" (also .nasm, .inc, .s): the file and the line. */
static bool asm_location(Str location, Str *file, int *line) {
    size_t colon = location.length;
    while (colon > 0 && location.data[colon - 1] != ':') {
        colon -= 1;
    }
    if (colon == 0 || colon == location.length) {
        return false;
    }
    int number = 0;
    for (size_t i = colon; i < location.length; i++) {
        if (location.data[i] < '0' || location.data[i] > '9') {
            return false;
        }
        number = number * 10 + (location.data[i] - '0');
    }
    Str path = str_slice(location, 0, colon - 1);
    if (!ends_with_ignoring_case(path, STR_LIT(".asm")) && !ends_with_ignoring_case(path, STR_LIT(".nasm"))
        && !ends_with_ignoring_case(path, STR_LIT(".inc")) && !ends_with_ignoring_case(path, STR_LIT(".s"))) {
        return false;
    }
    *file = path;
    *line = number;
    return true;
}

bool gdb_session_break_insert(GdbSession *session, Arena *arena, Str location, bool temporary,
                              Str condition, Str *number, Error *error) {
    Str file;
    int line;
    if (session->source_map != nullptr && asm_location(location, &file, &line)) {
        if (!file_is_absolute(file) && session->project != nullptr) {
            file = file_join(arena, session->project->root, file);
        }
        file = file_full_path(arena, file);
        if (gdb_session_state(session) == GDB_STATE_IDLE) {
            *(GdbPendingBreak *)vec_push(&session->pending_breaks) =
                (GdbPendingBreak){ str_copy(&session->arena, file), line };
            *number = STR_LIT("pendente");
            return true;
        }
        return asm_break(session, arena, file, line, temporary, condition, number, error);
    }
    Str options = break_options(arena, temporary, condition);
    Str quoted = mi_quote(arena, location);
    MiRecord answer;
    if (!send(session, arena, COMMAND_TIMEOUT, &answer, error, "-break-insert %.*s%.*s",
              STR_PRINT(options), STR_PRINT(quoted))) {
        return false;
    }
    *number = breakpoint_number(arena, &answer);
    return true;
}

bool gdb_session_break_delete(GdbSession *session, Arena *arena, Str number, Error *error) {
    Str spaced = str_copy(arena, number);
    for (size_t i = 0; i < spaced.length; i++) {
        if (spaced.data[i] == ',') {
            ((char *)spaced.data)[i] = ' ';
        }
    }
    return send(session, arena, COMMAND_TIMEOUT, nullptr, error, "-break-delete %.*s",
                STR_PRINT(spaced));
}

bool gdb_session_watch(GdbSession *session, Arena *arena, Str expression, Str kind, Str *number,
                       Error *error) {
    const char *flag = str_equal(kind, STR_LIT("read")) ? "-r "
                       : str_equal(kind, STR_LIT("access")) ? "-a " : "";
    Str quoted = mi_quote(arena, expression);
    MiRecord answer;
    if (!send(session, arena, COMMAND_TIMEOUT, &answer, error, "-break-watch %s%.*s", flag,
              STR_PRINT(quoted))) {
        return false;
    }
    const Value *point = mi_member(answer.data, "wpt");
    if (point == nullptr) {
        point = mi_member(answer.data, "hw-rwpt");
    }
    if (point == nullptr) {
        point = mi_member(answer.data, "hw-awpt");
    }
    Str found = mi_string(point, "number");
    *number = found.length > 0 ? str_copy(arena, found) : STR_LIT("?");
    return true;
}

/* The number of a user breakpoint (enabled, not temporary) exactly at `address`. */
static bool breakpoint_at(GdbSession *session, Arena *arena, uint64_t address, Str *number) {
    MiRecord answer;
    Error error;
    if (!send(session, arena, COMMAND_TIMEOUT, &answer, &error, "-break-list")) {
        return false;
    }
    const Value *body = mi_member(mi_member(answer.data, "BreakpointTable"), "body");
    for (size_t i = 0; body != nullptr && body->kind == VALUE_ARRAY && i < body->items.count; i++) {
        const Value *item = value_array_at(body, i);
        const Value *point = mi_member(item, "bkpt");
        if (point == nullptr) {
            point = item;
        }
        if (point->kind != VALUE_OBJECT || str_equal(mi_string(point, "disp"), STR_LIT("del"))
            || str_equal(mi_string(point, "enabled"), STR_LIT("n"))) {
            continue;
        }
        bool is_here = false;
        uint64_t at;
        if (number_of(mi_string(point, "addr"), &at) && at == address) {
            is_here = true;
        }
        const Value *locations = mi_member(point, "locations");
        for (size_t l = 0; !is_here && locations != nullptr && locations->kind == VALUE_ARRAY
                           && l < locations->items.count; l++) {
            const Value *location = value_array_at(locations, l);
            is_here = location->kind == VALUE_OBJECT
                      && number_of(mi_string(location, "addr"), &at) && at == address;
        }
        if (is_here) {
            *number = str_copy(arena, mi_string(point, "number"));
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ running */

bool gdb_session_start(GdbSession *session, Arena *arena, double timeout, GdbStop *stop,
                       Error *error) {
    Error ignored;
    if (!send(session, arena, COMMAND_TIMEOUT, nullptr, &ignored, "-exec-run --start")
        && !send(session, arena, COMMAND_TIMEOUT, nullptr, error,
                 "-interpreter-exec console starti")) {
        return false;
    }
    gdb_session_wait_stop(session, arena, timeout, stop);
    if (gdb_stop_exited(stop)) {
        return true;
    }
    hold_console(session, arena);
    gdb_session_resolve_map(session, arena);
    for (size_t i = 0; i < session->pending_breaks.count; i++) {
        const GdbPendingBreak *pending = vec_at(&session->pending_breaks, i);
        Str number;
        if (!asm_break(session, arena, pending->file, pending->line, false, (Str){ 0 }, &number,
                       error)) {
            return false;
        }
    }
    session->pending_breaks.count = 0;
    return true;
}

bool gdb_session_breakpoint_stop(GdbSession *session, Arena *arena, const GdbStop *stop,
                                 GdbStop *hit) {
    Str number;
    if (!stop->has_address || !breakpoint_at(session, arena, stop->address, &number)) {
        return false;
    }
    *hit = *stop;
    hit->reason = STR_LIT("breakpoint-hit");
    hit->signal = (Str){ 0 };
    hit->meaning = (Str){ 0 };
    hit->has_exit_code = false;
    hit->breakpoint = number;
    hit->raw = value_copy(arena, stop->raw);
    value_object_set(hit->raw, STR_LIT("reason"), value_new_string(arena, hit->reason));
    value_object_set(hit->raw, STR_LIT("bkptno"), value_new_string(arena, number));
    remember_stop(session, hit);
    return true;
}

static const char *execution_command(GdbExecution what) {
    switch (what) {
    case GDB_CONTINUE: return "-exec-continue";
    case GDB_STEP: return "-exec-step";
    case GDB_NEXT: return "-exec-next";
    case GDB_STEP_INSTRUCTION: return "-exec-step-instruction";
    case GDB_NEXT_INSTRUCTION: return "-exec-next-instruction";
    case GDB_FINISH: return "-exec-finish";
    }
    return "-exec-continue";
}

bool gdb_session_execute(GdbSession *session, Arena *arena, GdbExecution what, double timeout,
                         GdbStop *stop, Error *error) {
    if (!send(session, arena, COMMAND_TIMEOUT, nullptr, error, "%s", execution_command(what))) {
        return false;
    }
    gdb_session_wait_stop(session, arena, timeout, stop);
    return true;
}

bool gdb_session_run(GdbSession *session, Arena *arena, double timeout, GdbStop *stop,
                     Error *error) {
    GdbStop started;
    if (!gdb_session_start(session, arena, timeout, &started, error)) {
        return false;
    }
    if (gdb_stop_exited(&started) || gdb_stop_crashed(&started)) {
        *stop = started;
        return true;
    }
    if (gdb_session_breakpoint_stop(session, arena, &started, stop)) {
        return true;
    }
    return gdb_session_execute(session, arena, GDB_CONTINUE, timeout, stop, error);
}

bool gdb_session_interrupt(GdbSession *session, Error *error) {
    Arena arena;
    arena_init(&arena, 4096);
    bool ok = send(session, &arena, COMMAND_TIMEOUT, nullptr, error, "-exec-interrupt");
    arena_free(&arena);
    return ok;
}

bool gdb_session_terminate_program(GdbSession *session) {
    mutex_lock(&session->lock);
    bool has_pid = session->has_pid;
    uint32_t pid = session->pid;
    mutex_unlock(&session->lock);
    return has_pid && process_terminate_id(pid);
}

void gdb_session_kill(GdbSession *session) {
    Arena arena;
    arena_init(&arena, 4096);
    Error ignored;
    (void)send(session, &arena, COMMAND_TIMEOUT, nullptr, &ignored,
               "-interpreter-exec console kill");
    arena_free(&arena);
    set_state(session, GDB_STATE_EXITED);
}

/* ------------------------------------------------------------------ state */

/* Asks gdb for the register names once per session. */
static bool load_register_names(GdbSession *session, Arena *arena, Error *error) {
    if (session->register_names.item_size == 0) {
        MiRecord answer;
        if (!send(session, arena, COMMAND_TIMEOUT, &answer, error, "-data-list-register-names")) {
            return false;
        }
        vec_init(&session->register_names, &session->arena, sizeof(Str));
        const Value *names = mi_member(answer.data, "register-names");
        for (size_t i = 0; names != nullptr && names->kind == VALUE_ARRAY && i < names->items.count;
             i++) {
            const Value *name = value_array_at(names, i);
            *(Str *)vec_push(&session->register_names) =
                name->kind == VALUE_STRING ? str_copy(&session->arena, name->string) : (Str){ 0 };
        }
    }
    return true;
}

bool gdb_session_registers(GdbSession *session, Arena *arena, Vec *registers, Error *error) {
    if (!load_register_names(session, arena, error)) {
        return false;
    }
    MiRecord answer;
    if (!send(session, arena, COMMAND_TIMEOUT, &answer, error,
              "-data-list-register-values --skip-unavailable x")) {
        return false;
    }
    vec_init(registers, arena, sizeof(GdbRegister));
    const Value *values = mi_member(answer.data, "register-values");
    for (size_t i = 0; values != nullptr && values->kind == VALUE_ARRAY && i < values->items.count;
         i++) {
        const Value *item = value_array_at(values, i);
        uint64_t index;
        uint64_t value;
        if (!number_of(mi_string(item, "number"), &index) || index >= session->register_names.count) {
            continue;
        }
        Str name = *(Str *)vec_at(&session->register_names, index);
        if (name.length > 0 && number_of(mi_string(item, "value"), &value)) {
            *(GdbRegister *)vec_push(registers) = (GdbRegister){ name, value };
        }
    }
    return true;
}

bool gdb_register_value(const Vec *registers, const char *name, uint64_t *value) {
    Str wanted = str_from_cstr(name);
    for (size_t i = 0; i < registers->count; i++) {
        const GdbRegister *reg = vec_at(registers, i);
        if (str_equal(reg->name, wanted)) {
            *value = reg->value;
            return true;
        }
    }
    return false;
}

/* The numbers of gdb's float display, as the Python version finds them: an optional '-',
   digits and dots, an optional complete exponent; or "nan" or "inf". */
static size_t float_token(Str text, size_t at) {
    size_t i = at;
    if (i < text.length && text.data[i] == '-') {
        i += 1;
    }
    size_t digits = i;
    while (i < text.length && ((text.data[i] >= '0' && text.data[i] <= '9') || text.data[i] == '.')) {
        i += 1;
    }
    if (i > digits) {
        if (i < text.length && text.data[i] == 'e') {
            size_t e = i + 1;
            if (e < text.length && (text.data[e] == '+' || text.data[e] == '-')) {
                e += 1;
            }
            size_t exponent = e;
            while (e < text.length && text.data[e] >= '0' && text.data[e] <= '9') {
                e += 1;
            }
            if (e > exponent) {
                i = e;
            }
        }
        return i - at;
    }
    Str rest = str_slice(text, at, text.length);
    return str_starts_with(rest, STR_LIT("nan")) || str_starts_with(rest, STR_LIT("inf")) ? 3 : 0;
}

int gdb_session_xmm(GdbSession *session, Arena *arena, int n, double floats[4]) {
    Str expression = mi_quote(arena, str_format(arena, "$xmm%d.v4_float", n));
    MiRecord answer;
    Error error;
    if (!send(session, arena, COMMAND_TIMEOUT, &answer, &error, "-data-evaluate-expression %.*s",
              STR_PRINT(expression))) {
        return -1;
    }
    Str value = mi_string(answer.data, "value");
    int count = 0;
    for (size_t at = 0; at < value.length;) {
        size_t length = float_token(value, at);
        if (length == 0) {
            at += 1;
            continue;
        }
        char *token = str_to_cstr(arena, str_slice(value, at, at + length));
        char *end;
        double number = strtod(token, &end);
        if (*end != '\0') {
            return -1;                  /* "." or "1.2.3": not a number, as float() says */
        }
        if (count < 4) {
            floats[count] = number;
        }
        count += count < 4;
        at += length;
    }
    return count;
}

/* N for the name "xmmN" with N from 0 to 15, otherwise -1. */
static int xmm_number(Str name) {
    uint64_t number;
    return str_starts_with(name, STR_LIT("xmm"))
                   && number_of(str_slice(name, 3, name.length), &number) && number < 16
               ? (int)number
               : -1;
}

/* The digits after "uint128 = 0x" in gdb's hexadecimal display of an xmm register,
   completed to 32; false when it is not there. */
static bool vector_digits(Arena *arena, Str text, Str *hex) {
    Str field = STR_LIT("uint128 = 0x");
    size_t at;
    if (!str_find(text, field, &at)) {
        return false;
    }
    size_t start = at + field.length;
    size_t end = start;
    while (end < text.length && isxdigit((unsigned char)text.data[end])) {
        end += 1;
    }
    if (end == start || end - start > 32) {
        return false;
    }
    Str digits = str_slice(text, start, end);
    static const char ZEROS[] = "00000000000000000000000000000000";
    *hex = str_format(arena, "%.*s%.*s", (int)(32 - digits.length), ZEROS, STR_PRINT(digits));
    return true;
}

Vec gdb_session_vectors(GdbSession *session, Arena *arena) {
    Vec vectors;
    vec_init(&vectors, arena, sizeof(GdbVectorRegister));
    Error ignored;
    if (!load_register_names(session, arena, &ignored)) {
        return vectors;
    }
    StrBuilder numbers;
    str_builder_init(&numbers, arena);
    for (size_t i = 0; i < session->register_names.count; i++) {
        if (xmm_number(*(Str *)vec_at(&session->register_names, i)) >= 0) {
            str_builder_append_format(&numbers, " %zu", i);
        }
    }
    MiRecord answer;
    if (numbers.length == 0
        || !send(session, arena, COMMAND_TIMEOUT, &answer, &ignored,
                 "-data-list-register-values --skip-unavailable x%.*s",
                 STR_PRINT(str_builder_result(&numbers)))) {
        return vectors;
    }
    const Value *values = mi_member(answer.data, "register-values");
    for (size_t i = 0; values != nullptr && values->kind == VALUE_ARRAY && i < values->items.count;
         i++) {
        const Value *item = value_array_at(values, i);
        uint64_t index;
        Str hex;
        if (number_of(mi_string(item, "number"), &index) && index < session->register_names.count
            && vector_digits(arena, mi_string(item, "value"), &hex)) {
            int number = xmm_number(*(Str *)vec_at(&session->register_names, index));
            *(GdbVectorRegister *)vec_push(&vectors) = (GdbVectorRegister){ number, hex };
        }
    }
    return vectors;
}

/* gdb names a thread "Thread PROCESS.0xTHREAD". Only the selected one is asked for: the whole
   list would walk the stack of every thread. */
bool gdb_session_thread_id(GdbSession *session, Arena *arena, uint32_t *thread_id) {
    uint64_t number;
    Str text;
    Error ignored;
    MiRecord answer;
    if (!gdb_session_evaluate(session, arena, STR_LIT("$_thread"), &text, &ignored)
        || !number_of(text, &number) || number == 0
        || !send(session, arena, COMMAND_TIMEOUT, &answer, &ignored, "-thread-info %llu",
                 (unsigned long long)number)) {
        return false;
    }
    const Value *threads = mi_member(answer.data, "threads");
    if (threads == nullptr || threads->kind != VALUE_ARRAY || threads->items.count == 0) {
        return false;
    }
    Str target = mi_string(value_array_at(threads, 0), "target-id");
    size_t dot;
    if (!str_starts_with(target, STR_LIT("Thread ")) || !str_find(target, STR_LIT(".0x"), &dot)) {
        return false;
    }
    size_t end = dot + 3;
    while (end < target.length && isxdigit((unsigned char)target.data[end])) {
        end += 1;
    }
    if (!number_of(str_slice(target, dot + 1, end), &number) || number > UINT32_MAX) {
        return false;
    }
    *thread_id = (uint32_t)number;
    return true;
}

static int hex_digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10;
}

bool gdb_session_read_memory(GdbSession *session, Arena *arena, uint64_t address, size_t size,
                             Str *bytes) {
    MiRecord answer;
    Error error;
    if (!send(session, arena, COMMAND_TIMEOUT, &answer, &error,
              "-data-read-memory-bytes 0x%llx %zu", (unsigned long long)address, size)) {
        return false;
    }
    const Value *memory = mi_member(answer.data, "memory");
    if (memory == nullptr || memory->kind != VALUE_ARRAY || memory->items.count == 0) {
        return false;
    }
    Str contents = mi_string(value_array_at(memory, 0), "contents");
    char *data = arena_alloc(arena, contents.length / 2 + 1);
    for (size_t i = 0; i + 1 < contents.length; i += 2) {
        data[i / 2] = (char)(hex_digit(contents.data[i]) * 16 + hex_digit(contents.data[i + 1]));
    }
    *bytes = (Str){ data, contents.length / 2 };
    return true;
}

bool gdb_session_evaluate(GdbSession *session, Arena *arena, Str expression, Str *value,
                          Error *error) {
    Str quoted = mi_quote(arena, expression);
    MiRecord answer;
    if (!send(session, arena, COMMAND_TIMEOUT, &answer, error, "-data-evaluate-expression %.*s",
              STR_PRINT(quoted))) {
        return false;
    }
    *value = mi_string(answer.data, "value");
    return true;
}

static bool evaluate_number(GdbSession *session, Arena *arena, const char *expression,
                            uint64_t *value) {
    Str text;
    Error error;
    return gdb_session_evaluate(session, arena, str_from_cstr(expression), &text, &error)
           && number_of(text, value);
}

bool gdb_session_console(GdbSession *session, Arena *arena, Str command, Str *text, Error *error) {
    return gdb_client_console(&session->client, arena, command, COMMAND_TIMEOUT, text, error);
}

bool gdb_session_command(GdbSession *session, Arena *arena, Str command, double timeout,
                         MiRecord *answer, Error *error) {
    return gdb_client_command(&session->client, arena, command, timeout, answer, error);
}

bool gdb_session_backtrace(GdbSession *session, Arena *arena, int limit, Vec *frames,
                           Error *error) {
    MiRecord answer;
    if (!send(session, arena, COMMAND_TIMEOUT, &answer, error, "-stack-list-frames 0 %d",
              limit - 1)) {
        return false;
    }
    vec_init(frames, arena, sizeof(GdbFrame));
    const Value *stack = mi_member(answer.data, "stack");
    for (size_t i = 0; stack != nullptr && stack->kind == VALUE_ARRAY && i < stack->items.count;
         i++) {
        const Value *item = value_array_at(stack, i);
        const Value *frame = mi_member(item, "frame");
        if (frame == nullptr) {
            frame = item;
        }
        GdbFrame *out = vec_push(frames);
        uint64_t number;
        out->level = number_of(mi_string(frame, "level"), &number) ? (int)number
                                                                   : (int)(frames->count - 1);
        if (!number_of(mi_string(frame, "addr"), &out->address)) {
            out->address = 0;
        }
        out->is_from_gdb = true;
        out->function = mi_string(frame, "func");
        out->file = mi_string(frame, "fullname");
        if (out->file.length == 0) {
            out->file = mi_string(frame, "file");
        }
        out->line = number_of(mi_string(frame, "line"), &number) ? (int)number : 0;
        /* Above frame 0 the address is a return address; the line is the call's. */
        out->asm_line = gdb_session_asm_line(session, out->level == 0 ? out->address
                                                                       : out->address - 1);
    }
    return true;
}

bool gdb_session_disassemble(GdbSession *session, Arena *arena, uint64_t start, uint64_t end,
                             Vec *instructions, Error *error) {
    MiRecord answer;
    if (!send(session, arena, COMMAND_TIMEOUT, &answer, error,
              "-data-disassemble -s 0x%llx -e 0x%llx -- 0", (unsigned long long)start,
              (unsigned long long)end)) {
        return false;
    }
    vec_init(instructions, arena, sizeof(GdbInstruction));
    const Value *list = mi_member(answer.data, "asm_insns");
    for (size_t i = 0; list != nullptr && list->kind == VALUE_ARRAY && i < list->items.count; i++) {
        const Value *item = value_array_at(list, i);
        GdbInstruction *out = vec_push(instructions);
        if (!number_of(mi_string(item, "address"), &out->address)) {
            out->address = 0;
        }
        out->text = mi_string(item, "inst");
    }
    return true;
}

bool gdb_session_instruction_at(GdbSession *session, Arena *arena, uint64_t address, Str *text) {
    Vec instructions;
    Error error;
    if (!gdb_session_disassemble(session, arena, address, address + 16, &instructions, &error)
        || instructions.count == 0) {
        return false;
    }
    *text = ((GdbInstruction *)vec_at(&instructions, 0))->text;
    return true;
}

/* "  name + 12 in section .text": the name, when the text has that shape from its start. */
static bool symbol_of_info(Str text, Str *name) {
    size_t at = 0;
    while (at < text.length && str_is_space(text.data[at])) {
        at += 1;
    }
    size_t start = at;
    while (at < text.length && !str_is_space(text.data[at])) {
        at += 1;
    }
    if (at == start) {
        return false;
    }
    Str rest = str_slice(text, at, text.length);
    if (str_starts_with(rest, STR_LIT(" + "))) {
        size_t digits = 3;
        while (digits < rest.length && rest.data[digits] >= '0' && rest.data[digits] <= '9') {
            digits += 1;
        }
        if (digits > 3) {
            rest = str_slice(rest, digits, rest.length);
        }
    }
    if (!str_starts_with(rest, STR_LIT(" in section"))) {
        return false;
    }
    *name = str_slice(text, start, at);
    return true;
}

/* `Line 12 of "file.c"` anywhere in the text. */
static bool line_of_info(Str text, int *line, Str *file) {
    for (size_t at = 0; at + 5 <= text.length; at++) {
        Str rest = str_slice(text, at, text.length);
        if (!str_starts_with(rest, STR_LIT("Line "))) {
            continue;
        }
        size_t i = 5;
        int number = 0;
        while (i < rest.length && rest.data[i] >= '0' && rest.data[i] <= '9') {
            number = number * 10 + (rest.data[i] - '0');
            i += 1;
        }
        if (i == 5 || !str_starts_with(str_slice(rest, i, rest.length), STR_LIT(" of \""))) {
            continue;
        }
        size_t name_start = i + 5;
        size_t name_end = name_start;
        while (name_end < rest.length && rest.data[name_end] != '"') {
            name_end += 1;
        }
        if (name_end == name_start || name_end == rest.length) {
            continue;
        }
        *line = number;
        *file = str_slice(rest, name_start, name_end);
        return true;
    }
    return false;
}

void gdb_session_symbol_at(GdbSession *session, Arena *arena, uint64_t address, Str *function,
                           Str *file, int *line) {
    *function = (Str){ 0 };
    *file = (Str){ 0 };
    *line = 0;
    Str text;
    Error error;
    if (!gdb_session_console(session, arena, str_format(arena, "info symbol 0x%llx",
                                                        (unsigned long long)address),
                             &text, &error)) {
        return;
    }
    (void)symbol_of_info(text, function);
    if (gdb_session_console(session, arena, str_format(arena, "info line *0x%llx",
                                                       (unsigned long long)address),
                            &text, &error)) {
        (void)line_of_info(text, line, file);
    }
}

Str gdb_frame_where(Arena *arena, const GdbFrame *frame) {
    if (frame->asm_line != nullptr) {
        return str_format(arena, "%.*s:%d", STR_PRINT(file_name_of(frame->asm_line->file)),
                          frame->asm_line->line);
    }
    if (frame->file.length > 0) {
        return str_format(arena, "%.*s:%d", STR_PRINT(file_name_of(frame->file)), frame->line);
    }
    return str_format(arena, "0x%llx", (unsigned long long)frame->address);
}

/* ------------------------------------------------------------------ the analysis */

const GdbAnalysis *gdb_session_analysis(GdbSession *session) {
    if (session->has_analysis) {
        return &session->analysis;
    }
    if (session->project == nullptr || session->tables == nullptr) {
        return nullptr;
    }
    Arena *arena = &session->arena;
    Vec tables;
    vec_init(&tables, arena, sizeof(NasmSymbolTable));
    for (size_t i = 0; i < session->table_count; i++) {
        *(NasmSymbolTable *)vec_push(&tables) = session->tables[i];
    }
    program_init(&session->analysis.program, arena, session->project, &tables);
    session->analysis.stack = stack_analyze(&session->analysis.program);
    Error error;
    if (!check_project(arena, session->project, (Str){ 0 }, nullptr, false,
                       &session->analysis.findings, &error)) {
        /* Debugging goes on without the findings. */
        vec_init(&session->analysis.findings, arena, sizeof(Finding *));
    }
    session->has_analysis = true;
    return &session->analysis;
}

static bool depth_at(const GdbAnalysis *analysis, const NasmSourceLine *line, int64_t *depth) {
    const StackDepth *recorded = &analysis->stack.depths[line->unit][line->statement];
    *depth = recorded->bytes;
    return recorded->is_reached && recorded->is_known;
}

static void name_from_owner(const GdbAnalysis *analysis, GdbFrame *frame) {
    const Function *owner = program_owner(&analysis->program, (size_t)frame->asm_line->unit,
                                          (size_t)frame->asm_line->statement);
    if (owner != nullptr) {
        frame->function = owner->name;
    }
}

bool gdb_session_full_backtrace(GdbSession *session, Arena *arena, int limit, Vec *frames,
                                Error *error) {
    Vec known;
    if (!gdb_session_backtrace(session, arena, limit, &known, error)) {
        return false;
    }
    const GdbAnalysis *analysis = gdb_session_analysis(session);
    size_t first_asm = known.count;
    for (size_t i = 0; i < known.count && first_asm == known.count; i++) {
        if (((GdbFrame *)vec_at(&known, i))->asm_line != nullptr) {
            first_asm = i;
        }
    }
    if (analysis == nullptr || first_asm == known.count) {
        *frames = known;
        return true;
    }
    vec_init(frames, arena, sizeof(GdbFrame));
    for (size_t i = 0; i <= first_asm; i++) {
        *(GdbFrame *)vec_push(frames) = *(GdbFrame *)vec_at(&known, i);
    }
    Error ignored;
    uint64_t sp = 0;
    bool has_sp = send(session, arena, COMMAND_TIMEOUT, nullptr, &ignored,
                       "-stack-select-frame %zu", first_asm)
                  && evaluate_number(session, arena, "$sp", &sp);
    (void)send(session, arena, COMMAND_TIMEOUT, nullptr, &ignored, "-stack-select-frame 0");

    GdbFrame *current = vec_at(frames, frames->count - 1);
    name_from_owner(analysis, current);
    GdbFrame frame = *current;
    while (has_sp && frame.asm_line != nullptr && frames->count < (size_t)limit) {
        int64_t depth;
        Str raw;
        if (!depth_at(analysis, frame.asm_line, &depth)
            || !gdb_session_read_memory(session, arena, sp + (uint64_t)depth, 8, &raw)
            || raw.length < 8) {
            break;
        }
        uint64_t return_address = 0;
        for (int b = 7; b >= 0; b--) {
            return_address = return_address << 8 | (uint8_t)raw.data[b];
        }
        sp += (uint64_t)depth + 8;
        frame = (GdbFrame){ .level = (int)frames->count, .address = return_address,
                            .asm_line = gdb_session_asm_line(session, return_address - 1) };
        if (frame.asm_line != nullptr) {
            name_from_owner(analysis, &frame);
        } else {
            gdb_session_symbol_at(session, arena, return_address, &frame.function, &frame.file,
                                  &frame.line);
        }
        *(GdbFrame *)vec_push(frames) = frame;
    }
    return true;
}

/* ------------------------------------------------------------------ stepping by .asm line */

bool gdb_session_step_line(GdbSession *session, Arena *arena, bool into, double timeout,
                           GdbStop *stop, Error *error) {
    uint64_t pc;
    const NasmSourceLine *current = evaluate_number(session, arena, "$pc", &pc)
                                        ? gdb_session_asm_line(session, pc) : nullptr;
    if (current == nullptr) {
        return gdb_session_execute(session, arena, into ? GDB_STEP : GDB_NEXT, timeout, stop,
                                   error);
    }
    *stop = (GdbStop){ .reason = STR_LIT("end-stepping-range"), .raw = value_new_object(arena) };
    for (int i = 0; i < STEP_LINE_LIMIT; i++) {
        if (!gdb_session_execute(session, arena,
                                 into ? GDB_STEP_INSTRUCTION : GDB_NEXT_INSTRUCTION, timeout,
                                 stop, error)) {
            return false;
        }
        if (!str_equal(stop->reason, STR_LIT("end-stepping-range"))) {
            return true;
        }
        bool has_pc = stop->has_address;
        pc = stop->address;
        if (!has_pc) {
            has_pc = evaluate_number(session, arena, "$pc", &pc);
        }
        const NasmSourceLine *line = has_pc ? gdb_session_asm_line(session, pc) : nullptr;
        if (line == nullptr) {
            if (into) {
                return true;            /* into code without a map (C, a library): stop here */
            }
            continue;
        }
        if (line->line != current->line || !file_same_path(line->file, current->file)) {
            return true;
        }
    }
    return true;
}

bool gdb_session_finish_asm(GdbSession *session, Arena *arena, double timeout, GdbStop *stop,
                            Error *error) {
    uint64_t pc;
    const NasmSourceLine *current = evaluate_number(session, arena, "$pc", &pc)
                                        ? gdb_session_asm_line(session, pc) : nullptr;
    const GdbAnalysis *analysis = gdb_session_analysis(session);
    int64_t depth;
    uint64_t sp;
    Str raw;
    if (current == nullptr || analysis == nullptr || !depth_at(analysis, current, &depth)
        || !evaluate_number(session, arena, "$sp", &sp)
        || !gdb_session_read_memory(session, arena, sp + (uint64_t)depth, 8, &raw)
        || raw.length < 8) {
        return gdb_session_execute(session, arena, GDB_FINISH, timeout, stop, error);
    }
    uint64_t return_address = 0;
    for (int b = 7; b >= 0; b--) {
        return_address = return_address << 8 | (uint8_t)raw.data[b];
    }
    if (!send(session, arena, COMMAND_TIMEOUT, nullptr, error, "-break-insert -t *0x%llx",
              (unsigned long long)return_address)) {
        return false;
    }
    return gdb_session_execute(session, arena, GDB_CONTINUE, timeout, stop, error);
}
