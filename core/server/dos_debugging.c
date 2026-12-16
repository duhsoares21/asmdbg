/*
 * server/dos_debugging.c — what only the DOS debugger has. See dos_debugging.h.
 *
 * The shapes and messages are the Python version's (asmdbg/ui/server.py and
 * asmdbg/dos/session.py), so the UI's DOS panels work unchanged.
 */
#include "server/dos_debugging.h"

#include "base/file.h"
#include "dos/font.h"
#include "server/protocol.h"
#include "server/workspace.h"

/* ------------------------------------------------------------------ events */

static void send_event(Server *server, const char *name, const char *key, Value *(*make)(Arena *, void *),
                       void *argument) {
    Arena arena;
    arena_init(&arena, 4096);
    Value *event = value_new_object(&arena);
    protocol_set_string(event, &arena, "event", str_from_cstr(name));
    if (key != nullptr) {
        protocol_set(event, key, make(&arena, argument));
    }
    server_send(server, event);
    arena_free(&arena);
}

static Value *text_value(Arena *arena, void *text) {
    return value_new_string(arena, *(Str *)text);
}

static Value *bool_value(Arena *arena, void *flag) {
    return value_new_bool(arena, *(bool *)flag);
}

static Value *int_value(Arena *arena, void *number) {
    return value_new_integer(arena, *(int *)number);
}

static void on_output(void *context, Str text) {
    send_event(context, "output", "text", text_value, &text);
}

static void on_running(void *context) {
    send_event(context, "running", nullptr, nullptr, nullptr);
}

static void on_waiting_input(void *context, bool waiting) {
    send_event(context, "dos_input", "waiting", bool_value, &waiting);
}

static void on_speaker(void *context, int frequency) {
    send_event(context, "dos_speaker", "freq", int_value, &frequency);
}

static DosSessionEvents session_events(Server *server) {
    return (DosSessionEvents){ .context = server, .output = on_output, .running = on_running,
                               .waiting_input = on_waiting_input, .speaker = on_speaker };
}

/* The program's arguments joined by spaces, as DOS receives them. */
static Str joined_arguments(Arena *arena, const Server *server) {
    Vec arguments = workspace_run_arguments(server);
    StrBuilder joined;
    str_builder_init(&joined, arena);
    for (size_t i = 0; i < arguments.count; i++) {
        if (i > 0) {
            str_builder_append_char(&joined, ' ');
        }
        str_builder_append(&joined, *(Str *)vec_at(&arguments, i));
    }
    return str_builder_result(&joined);
}

/* ------------------------------------------------------------------ the session */

static void log_failure(Server *server, Arena *arena, Str what, const Error *error) {
    server_log(server, str_format(arena, "%.*s: %s", STR_PRINT(what), error->message));
}

bool dos_debugging_open_session(Server *server, Arena *arena, Error *error) {
    if (server->program.length == 0) {
        error_set(error, "projeto .COM sem 'sources' no asmdbg.toml");
        return false;
    }
    DosSession *session = &server->dos;
    if (!dos_session_init(session, server->program, joined_arguments(arena, server),
                          workspace_run_folder(server), nullptr, server->project.root, true, error)) {
        return false;
    }
    arena_init(&server->dos_program_arena, 1024 * 1024);
    Vec units;
    bool is_mapped = workspace_units(server, &server->dos_program_arena, &units, error)
                     && dos_program_load(&server->dos_program_arena, units.items, units.count,
                                         server->project.target == PROJECT_DOS_EXE,
                                         &server->dos_program, error);
    if (!is_mapped) {
        dos_session_free(session);
        arena_free(&server->dos_program_arena);
        return false;
    }
    mutex_lock(&server->session_lock);
    server->has_dos = true;
    server->has_dos_program = true;
    mutex_unlock(&server->session_lock);
    session->source_map = &server->dos_program.map;
    session->symbol_context = &server->dos_program;
    session->symbol_size = dos_program_symbol_size;
    session->events = session_events(server);
    session->speed = server->has_dos_speed ? server->dos_speed : 0;
    for (size_t i = 0; i < server->dos_watches.count; i++) {
        ServerDosWatch *watch = vec_at(&server->dos_watches, i);
        Error failure;
        watch->session_id = 0;
        if (!dos_session_watch(session, watch->expression, watch->kind, &watch->session_id, &failure)) {
            log_failure(server, arena, watch->expression, &failure);
        }
    }
    for (size_t i = 0; i < server->dos_int_breaks.count; i++) {
        ServerDosIntBreak *brk = vec_at(&server->dos_int_breaks, i);
        Error failure;
        brk->session_id = 0;
        if (!dos_session_int_break(session, brk->number, brk->ah, &brk->session_id, &failure)) {
            log_failure(server, arena, str_format(arena, "INT %02Xh", brk->number), &failure);
        }
    }
    return true;
}

/* ------------------------------------------------------------------ stops */

static bool is_crash_signal(const char *signal) {
    static const char *const CRASHES[] = { "SIGSEGV", "SIGILL", "SIGFPE", "SIGBUS", "SIGABRT" };
    for (size_t i = 0; signal != nullptr && i < 5; i++) {
        if (str_equal(str_from_cstr(signal), str_from_cstr(CRASHES[i]))) {
            return true;
        }
    }
    return false;
}

Value *dos_debugging_stop(Arena *arena, const DosStop *stop) {
    Value *result = value_new_object(arena);
    Str reason = str_from_cstr(stop->reason);
    protocol_set_string(result, arena, "reason", reason);
    protocol_set_string_or_null(result, arena, "signal",
                                stop->signal != nullptr ? str_from_cstr(stop->signal) : (Str){ 0 });
    protocol_set_string_or_null(result, arena, "meaning", stop->meaning);
    protocol_set_bool(result, arena, "exited", str_starts_with(reason, STR_LIT("exited")));
    protocol_set_bool(result, arena, "crashed",
                      str_equal(reason, STR_LIT("signal-received")) && is_crash_signal(stop->signal));
    if (stop->has_exit_code) {
        protocol_set_integer(result, arena, "exit_code", stop->exit_code);
    } else {
        protocol_set_null(result, arena, "exit_code");
    }
    if (stop->has_watch) {
        const DosWatchInfo *info = &stop->watch;
        Value *watch = value_new_object(arena);
        protocol_set_integer(watch, arena, "id", info->id);
        protocol_set_string(watch, arena, "expr", info->expression);
        protocol_set_integer(watch, arena, "addr", info->address);
        protocol_set_string(watch, arena, "access", info->is_read ? STR_LIT("r") : STR_LIT("w"));
        protocol_set_string(watch, arena, "old", info->old_hex);
        protocol_set_string(watch, arena, "new", info->new_hex);
        protocol_set_string(watch, arena, "by", info->by);
        protocol_set_string(watch, arena, "instruction", info->instruction);
        protocol_set_string(watch, arena, "text", info->text);
        protocol_set(result, "watch", watch);
    } else if (stop->has_reverse_watch) {
        Value *watch = value_new_object(arena);
        protocol_set_integer(watch, arena, "id", stop->reverse_watch_id);
        protocol_set_string(watch, arena, "expr", stop->reverse_watch_expression);
        protocol_set_string(watch, arena, "by", stop->reverse_watch_by);
        protocol_set_bool(watch, arena, "reverse", true);
        protocol_set(result, "watch", watch);
    }
    if (stop->has_int_break) {
        Value *brk = value_new_object(arena);
        protocol_set_integer(brk, arena, "int", stop->int_number);
        if (stop->int_ah < 0) {
            protocol_set_null(brk, arena, "ah");
        } else {
            protocol_set_integer(brk, arena, "ah", stop->int_ah);
        }
        protocol_set_string(brk, arena, "text", stop->int_text);
        protocol_set(result, "intbreak", brk);
    }
    if (stop->is_reverse) {
        protocol_set_bool(result, arena, "reverse", true);
    }
    return result;
}

/* ------------------------------------------------------------------ state */

/* "game.asm:12" of a source line. */
static Str line_place(Arena *arena, const NasmSourceLine *line) {
    return str_format(arena, "%.*s:%d", STR_PRINT(file_name_of(line->file)), line->line);
}

static bool was_register(const Server *server, Str name, uint64_t *value) {
    for (size_t i = 0; i < server->previous_registers.count; i++) {
        const GdbRegister *known = vec_at(&server->previous_registers, i);
        if (str_equal(known->name, name)) {
            *value = known->value;
            return true;
        }
    }
    return false;
}

static Value *register_list(Server *server, Arena *arena, const DosSession *session) {
    int count;
    const char *const *names = dos_session_register_names(session, &count);
    Value *list = value_new_array(arena);
    Vec now;
    vec_init(&now, &server->registers_arena, sizeof(GdbRegister));
    for (int i = 0; i < count; i++) {
        Str name = str_from_cstr(names[i]);
        uint32_t value = 0;
        (void)dos_session_register(session, name, &value);
        uint64_t before;
        Value *entry = value_new_object(arena);
        protocol_set_string(entry, arena, "name", name);
        protocol_set_integer(entry, arena, "value", value);
        protocol_set_bool(entry, arena, "changed", was_register(server, name, &before) && before != value);
        value_array_push(list, entry);
        *(GdbRegister *)vec_push(&now) = (GdbRegister){ name, value };
    }
    server->previous_registers = now;
    return list;
}

static Value *location_of(Arena *arena, const NasmSourceLine *line) {
    if (line == nullptr) {
        return value_new_null(arena);
    }
    Value *location = value_new_object(arena);
    protocol_set_string(location, arena, "file", line->file);
    protocol_set_integer(location, arena, "line", line->line);
    protocol_set_string(location, arena, "text", line->text);
    protocol_set_bool(location, arena, "asm", true);
    return location;
}

static bool frames_of(Arena *arena, const DosSession *session, Value **frames, Error *error) {
    Vec found;
    if (!dos_session_backtrace(session, arena, 32, &found, error)) {
        return false;
    }
    *frames = value_new_array(arena);
    for (size_t i = 0; i < found.count; i++) {
        const DosFrame *frame = vec_at(&found, i);
        Value *entry = value_new_object(arena);
        protocol_set_integer(entry, arena, "level", frame->level);
        protocol_set_integer(entry, arena, "addr", frame->address);
        protocol_set_string_or_null(entry, arena, "func", frame->function);
        protocol_set_string(entry, arena, "where", frame->line != nullptr
                                                       ? line_place(arena, frame->line)
                                                       : str_format(arena, "%#x", frame->address));
        if (frame->line != nullptr) {
            protocol_set_string(entry, arena, "file", frame->line->file);
            protocol_set_integer(entry, arena, "line", frame->line->line);
        }
        value_array_push(*frames, entry);
    }
    return true;
}

static bool disassembly_of(Arena *arena, const DosSession *session, uint32_t pc, Value **list,
                           Error *error) {
    Vec lines;
    if (!dos_session_disassemble(session, arena, pc > 32 ? pc - 32 : 0, pc + 48, &lines, error)) {
        return false;
    }
    *list = value_new_array(arena);
    for (size_t i = 0; i < lines.count; i++) {
        const DosDisassemblyLine *line = vec_at(&lines, i);
        const NasmSourceLine *source = dos_session_asm_line(session, line->address);
        Value *entry = value_new_object(arena);
        protocol_set_integer(entry, arena, "addr", line->address);
        protocol_set_string(entry, arena, "text", line->text);
        protocol_set_bool(entry, arena, "current", line->address == pc);
        protocol_set_string(entry, arena, "src", source != nullptr ? line_place(arena, source) : (Str){ 0 });
        value_array_push(*list, entry);
    }
    return true;
}

bool dos_debugging_state(Server *server, Arena *arena, Value **state, Error *error) {
    const DosSession *session = &server->dos;
    uint32_t pc;
    Value *frames;
    Value *disassembly;
    Vec words;
    if (!dos_session_pc(session, &pc, error) || !frames_of(arena, session, &frames, error)
        || !disassembly_of(arena, session, pc, &disassembly, error)
        || !dos_session_stack_words(session, arena, 24, &words, error)) {
        return false;
    }
    Value *registers = register_list(server, arena, session);
    uint32_t cs = 0;
    uint32_t ip = 0;
    uint32_t sp = 0;
    (void)dos_session_register(session, STR_LIT("cs"), &cs);
    (void)dos_session_register(session, STR_LIT("ip"), &ip);
    (void)dos_session_register(session, STR_LIT("sp"), &sp);
    Value *stack = value_new_array(arena);
    for (size_t i = 0; i < words.count; i++) {
        const DosStackWord *word = vec_at(&words, i);
        Value *entry = value_new_object(arena);
        protocol_set_integer(entry, arena, "addr", word->address);
        protocol_set_string(entry, arena, "seg_off", word->seg_off);
        protocol_set_integer(entry, arena, "value", word->value);
        protocol_set_string(entry, arena, "note", word->note);
        protocol_set_string(entry, arena, "frame", (Str){ 0 });
        protocol_set_bool(entry, arena, "aligned16", false);
        value_array_push(stack, entry);
    }
    *state = value_new_object(arena);
    protocol_set_bool(*state, arena, "running", true);
    protocol_set_string(*state, arena, "arch", STR_LIT("x86-16"));
    protocol_set_bool(*state, arena, "misaligned", false);
    protocol_set(*state, "registers", registers);
    protocol_set(*state, "xmm", value_new_array(arena));
    protocol_set_integer(*state, arena, "pc", pc);
    protocol_set_string(*state, arena, "cs_ip", str_format(arena, "%04X:%04X", cs, ip));
    protocol_set(*state, "location", location_of(arena, dos_session_asm_line(session, pc)));
    protocol_set(*state, "frames", frames);
    protocol_set(*state, "disassembly", disassembly);
    protocol_set_null(*state, arena, "rsp");
    protocol_set_null(*state, arena, "rsp_mod16");
    protocol_set_integer(*state, arena, "sp", sp);
    protocol_set(*state, "stack", stack);
    return true;
}

bool dos_debugging_explain(Server *server, Arena *arena, Value **explanation, Error *error) {
    DosExplanation found;
    if (!dos_session_explain(&server->dos, arena, &found, error)) {
        return false;
    }
    *explanation = value_new_object(arena);
    protocol_set_string(*explanation, arena, "text", found.text);
    protocol_set_string(*explanation, arena, "cause", found.cause);
    protocol_set_integer(*explanation, arena, "address", found.address);
    protocol_set_string(*explanation, arena, "instruction", found.instruction);
    protocol_set(*explanation, "findings", value_new_array(arena));
    return true;
}

/* ------------------------------------------------------------------ history and lists */

static bool is_stopped_dos(const Server *server) {
    if (!server->has_dos) {
        return false;
    }
    DosSessionState state = atomic_load(&server->dos.state);
    return state != DOS_SESSION_IDLE && state != DOS_SESSION_EXITED;
}

bool dos_debugging_history(Server *server, Arena *arena, const Value *args, Value **result,
                           Error *error) {
    bool has_limit;
    int64_t limit = 200;
    if (!protocol_optional_integer(args, "limit", &has_limit, &limit, error)) {
        return false;
    }
    *result = value_new_object(arena);
    if (!is_stopped_dos(server)) {
        protocol_set(*result, "items", value_new_array(arena));
        protocol_set_integer(*result, arena, "size", 0);
        protocol_set_integer(*result, arena, "capacity", 0);
        return true;
    }
    Vec items;
    size_t size;
    size_t capacity;
    if (!dos_session_history(&server->dos, arena, has_limit ? (size_t)limit : 200, &items, &size,
                             &capacity, error)) {
        return false;
    }
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < items.count; i++) {
        const DosHistoryItem *item = vec_at(&items, i);
        Value *entry = value_new_object(arena);
        protocol_set_integer(entry, arena, "addr", item->address);
        protocol_set_string(entry, arena, "seg_off", item->seg_off);
        protocol_set_string(entry, arena, "text", item->text);
        protocol_set_string_or_null(entry, arena, "file", item->line != nullptr ? item->line->file : (Str){ 0 });
        if (item->line != nullptr) {
            protocol_set_integer(entry, arena, "line", item->line->line);
        } else {
            protocol_set_null(entry, arena, "line");
        }
        protocol_set_string(entry, arena, "src", item->source);
        value_array_push(list, entry);
    }
    protocol_set(*result, "items", list);
    protocol_set_integer(*result, arena, "size", (int64_t)size);
    protocol_set_integer(*result, arena, "capacity", (int64_t)capacity);
    return true;
}

bool dos_debugging_debug_list(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                              Value **result, [[maybe_unused]] Error *error) {
    Value *watches = value_new_array(arena);
    for (size_t i = 0; i < server->dos_watches.count; i++) {
        const ServerDosWatch *watch = vec_at(&server->dos_watches, i);
        Str where = { 0 };
        for (size_t s = 0; server->has_dos && s < server->dos.watches.count; s++) {
            const DosSessionWatch *known = vec_at(&server->dos.watches, s);
            if (watch->session_id != 0 && known->id == watch->session_id) {
                where = str_format(arena, "%.*s, %u bytes",
                                   STR_PRINT(dos_session_seg_off(&server->dos, known->start)), known->size);
            }
        }
        Value *entry = value_new_object(arena);
        protocol_set_string(entry, arena, "id", watch->id);
        protocol_set_string(entry, arena, "expr", watch->expression);
        protocol_set_string(entry, arena, "kind", watch->kind);
        protocol_set_string(entry, arena, "where", where);
        value_array_push(watches, entry);
    }
    Value *breaks = value_new_array(arena);
    for (size_t i = 0; i < server->dos_int_breaks.count; i++) {
        const ServerDosIntBreak *brk = vec_at(&server->dos_int_breaks, i);
        Value *entry = value_new_object(arena);
        protocol_set_string(entry, arena, "id", brk->id);
        protocol_set_integer(entry, arena, "int", brk->number);
        if (brk->ah < 0) {
            protocol_set_null(entry, arena, "ah");
        } else {
            protocol_set_integer(entry, arena, "ah", brk->ah);
        }
        value_array_push(breaks, entry);
    }
    *result = value_new_object(arena);
    protocol_set(*result, "watches", watches);
    protocol_set(*result, "int_breaks", breaks);
    return true;
}

/* ------------------------------------------------------------------ keyboard, screen, speed */

/* The machine that gets keys and shows the screen: the debugging session's, or the one of
   "run without debugging". Under session_lock. */
static DosSession *target_session(Server *server, Error *error) {
    if (server->has_dos && server->dos.has_machine) {
        return &server->dos;
    }
    if (server->has_nodebug_dos && server->nodebug_dos.has_machine) {
        return &server->nodebug_dos;
    }
    error_set(error, "nenhum programa DOS em execucao");
    return nullptr;
}

bool dos_debugging_key(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error) {
    mutex_lock(&server->session_lock);
    DosSession *session = target_session(server, error);
    bool is_done = session != nullptr
                   && dos_session_feed_keys(session, protocol_optional_string(args, "text", (Str){ 0 }),
                                            protocol_optional_string(args, "key", (Str){ 0 }), error);
    mutex_unlock(&server->session_lock);
    *result = value_new_object(arena);
    return is_done;
}

bool dos_debugging_key_event(Server *server, Arena *arena, const Value *args, Value **result,
                             Error *error) {
    int64_t scan;
    if (!protocol_integer(args, "scan", &scan, error)) {
        return false;
    }
    if (scan <= 0 || scan >= 0x80) {
        error_set(error, "scancode invalido: %lld", (long long)scan);
        return false;
    }
    mutex_lock(&server->session_lock);
    DosSession *session = target_session(server, error);
    if (session != nullptr) {
        dos_session_key_event(session, (uint8_t)scan, protocol_optional_bool(args, "down", true),
                              protocol_optional_bool(args, "extended", false));
    }
    mutex_unlock(&server->session_lock);
    *result = value_new_object(arena);
    return session != nullptr;
}

bool dos_debugging_speed(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error) {
    bool has_speed;
    int64_t speed = 0;
    if (!protocol_optional_integer(args, "speed", &has_speed, &speed, error)) {
        return false;
    }
    if (has_speed && (speed < 1 || speed > 1000)) {
        error_set(error, "velocidade entre 1%% e 1000%% (ou maxima)");
        return false;
    }
    server->has_dos_speed = has_speed;
    server->dos_speed = (int)speed;
    mutex_lock(&server->session_lock);
    DosSession *sessions[] = { server->has_dos ? &server->dos : nullptr,
                               server->has_nodebug_dos ? &server->nodebug_dos : nullptr };
    bool is_done = true;
    for (size_t i = 0; i < 2 && is_done; i++) {
        if (sessions[i] != nullptr) {
            sessions[i]->speed = server->dos_speed;
            is_done = !sessions[i]->has_machine
                      || dos_session_set_speed(sessions[i], has_speed ? (int)speed : 0, error);
        }
    }
    mutex_unlock(&server->session_lock);
    *result = value_new_object(arena);
    if (has_speed) {
        protocol_set_integer(*result, arena, "speed", speed);
    } else {
        protocol_set_null(*result, arena, "speed");
    }
    return is_done;
}

bool dos_debugging_font([[maybe_unused]] Server *server, Arena *arena,
                        [[maybe_unused]] const Value *args, Value **result,
                        [[maybe_unused]] Error *error) {
    uint8_t *glyphs = arena_alloc(arena, DOS_FONT_8X16_SIZE);
    bool has_font = dos_font_load_8x16(glyphs);
    *result = value_new_object(arena);
    protocol_set_integer(*result, arena, "width", 8);
    protocol_set_integer(*result, arena, "height", 16);
    protocol_set_string_or_null(*result, arena, "font",
                                has_font ? protocol_base64(arena, (Str){ (const char *)glyphs,
                                                                        DOS_FONT_8X16_SIZE })
                                         : (Str){ 0 });
    return true;
}

static bool is_text_mode(uint8_t mode) {
    return mode <= 3 || mode == 7;
}

static Value *screen_of(Arena *arena, const DosMachine *machine, bool pixels) {
    Value *screen = value_new_object(arena);
    uint8_t mode = dos_machine_video_mode(machine);
    int row;
    int column;
    dos_machine_cursor(machine, &row, &column);
    protocol_set_integer(screen, arena, "mode", mode);
    Value *cursor = value_new_array(arena);
    value_array_push(cursor, value_new_integer(arena, row));
    value_array_push(cursor, value_new_integer(arena, column));
    protocol_set(screen, "cursor", cursor);
    protocol_set_bool(screen, arena, "waiting_input", atomic_load(&machine->waiting_input));
    protocol_set_integer(screen, arena, "speaker", dos_machine_speaker_frequency(machine));
    if (machine->speed > 0) {
        protocol_set_integer(screen, arena, "speed", machine->speed);
    } else {
        protocol_set_null(screen, arena, "speed");
    }
    if (mode == 0x13) {
        protocol_set_integer(screen, arena, "width", 320);
        protocol_set_integer(screen, arena, "height", 200);
        if (pixels) {
            uint8_t *raw = arena_alloc(arena, 64000);
            dos_machine_read(machine, 0xA0000, raw, 64000);
            protocol_set_string(screen, arena, "pixels", protocol_base64(arena, (Str){ (const char *)raw, 64000 }));
            Value *palette = value_new_array(arena);
            for (int c = 0; c < 256; c++) {
                Value *color = value_new_array(arena);
                for (int k = 0; k < 3; k++) {
                    value_array_push(color, value_new_integer(arena, machine->palette.colors[c][k]));
                }
                value_array_push(palette, color);
            }
            protocol_set(screen, "palette", palette);
        }
        return screen;
    }
    int columns = dos_machine_columns(machine);
    int rows = dos_machine_rows(machine);
    size_t size = (size_t)columns * (size_t)rows * 2;
    uint8_t *raw = arena_alloc(arena, size + 1);
    dos_machine_read(machine, 0xB8000, raw, size);
    Value *text = value_new_array(arena);
    for (int r = 0; is_text_mode(mode) && r < rows; r++) {
        value_array_push(text, value_new_string(arena, dos_machine_screen_line(machine, arena, r)));
    }
    protocol_set_integer(screen, arena, "cols", columns);
    protocol_set_integer(screen, arena, "rows", rows);
    protocol_set(screen, "text", text);
    protocol_set_string(screen, arena, "cells", protocol_base64(arena, (Str){ (const char *)raw, size }));
    return screen;
}

bool dos_debugging_screen(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error) {
    mutex_lock(&server->session_lock);
    DosSession *session = target_session(server, error);
    if (session != nullptr) {
        *result = screen_of(arena, &session->machine, protocol_optional_bool(args, "pixels", false));
    }
    mutex_unlock(&server->session_lock);
    return session != nullptr;
}

/* ------------------------------------------------------------------ run without debugging */

static void finish_run(void *argument) {
    Server *server = argument;
    DosSession *session = &server->nodebug_dos;
    DosStop stop;
    Error error;
    bool has_stop = dos_session_continue(session, &stop, &error);
    Arena arena;
    arena_init(&arena, 16 * 1024);
    Value *event = value_new_object(&arena);
    protocol_set_string(event, &arena, "event", STR_LIT("program_exited"));
    protocol_set_integer(event, &arena, "pid", 0);
    protocol_set_bool(event, &arena, "dos", true);
    if (has_stop && str_starts_with(str_from_cstr(stop.reason), STR_LIT("exited"))) {
        int code = stop.has_exit_code ? stop.exit_code : 0;
        protocol_set_integer(event, &arena, "code", code);
        protocol_set_string(event, &arena, "hex", str_format(&arena, "0x%02X", code));
    } else {
        protocol_set_null(event, &arena, "code");
        protocol_set_string(event, &arena, "hex", (Str){ 0 });
        Str message = !has_stop                 ? str_from_cstr(error.message)
                      : session->has_last_fault ? str_from_cstr(session->last_fault.message)
                                                : stop.meaning;
        protocol_set_string(event, &arena, "reason", has_stop ? str_from_cstr(stop.reason) : STR_LIT("error"));
        protocol_set_string_or_null(event, &arena, "signal",
                                    has_stop && stop.signal != nullptr ? str_from_cstr(stop.signal) : (Str){ 0 });
        protocol_set_string(event, &arena, "message", str_copy(&arena, message));
        DosExplanation explanation;
        bool is_pause = has_stop && stop.signal != nullptr && str_equal(str_from_cstr(stop.signal), STR_LIT("SIGINT"));
        if (has_stop && !is_pause && dos_session_explain(session, &arena, &explanation, &error)) {
            protocol_set_string(event, &arena, "explanation", explanation.text);
        }
    }
    server_send(server, event);
    arena_free(&arena);
}

bool dos_debugging_run_without_debugger(Server *server, Arena *arena, Value **result,
                                        Error *error) {
    if (server->program.length == 0) {
        error_set(error, "projeto .COM sem 'sources' no asmdbg.toml");
        return false;
    }
    mutex_lock(&server->session_lock);
    if (server->has_nodebug_dos) {
        dos_session_close(&server->nodebug_dos);
        thread_join(&server->nodebug_dos_thread);
        dos_session_free(&server->nodebug_dos);
        server->has_nodebug_dos = false;
    }
    DosSession *session = &server->nodebug_dos;
    Str arguments = joined_arguments(arena, server);
    DosStop stop;
    bool is_started = dos_session_init(session, server->program, arguments,
                                       workspace_run_folder(server), nullptr, (Str){ 0 }, true, error);
    if (is_started) {
        session->events = session_events(server);
        session->speed = server->has_dos_speed ? server->dos_speed : 0;
        is_started = dos_session_start(session, &stop, error);
        if (!is_started) {
            dos_session_free(session);
        }
    }
    if (is_started) {
        server->has_nodebug_dos = true;
    }
    mutex_unlock(&server->session_lock);
    if (!is_started) {
        return false;
    }
    Value *event = value_new_object(arena);
    protocol_set_string(event, arena, "event", STR_LIT("program_started"));
    protocol_set_integer(event, arena, "pid", 0);
    protocol_set_string(event, arena, "program", server->program);
    protocol_set_bool(event, arena, "dos", true);
    server_send(server, event);
    thread_start(&server->nodebug_dos_thread, finish_run, server);
    Vec run_arguments = workspace_run_arguments(server);
    *result = value_new_object(arena);
    protocol_set_integer(*result, arena, "pid", 0);
    protocol_set_string(*result, arena, "cwd", session->cwd);
    protocol_set(*result, "args", protocol_string_array(arena, &run_arguments));
    protocol_set_bool(*result, arena, "dos", true);
    return true;
}
