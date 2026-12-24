/*
 * server/debugging.c — running and inspecting the program. See debugging.h.
 *
 * The answers are the Python version's (asmdbg/ui/server.py): the same keys in the same
 * order, and the same messages, so the UI works unchanged on either server.
 */
#include "server/debugging.h"

#include <stdlib.h>
#include <string.h>

#include "base/clock.h"
#include "base/file.h"
#include "gdb/aligncheck.h"
#include "gdb/explain.h"
#include "server/dos_debugging.h"
#include "server/protocol.h"
#include "server/workspace.h"

/* Timeouts of the gdb commands, in seconds, as the Python session had them. */
constexpr double START_TIMEOUT = 60.0;
constexpr double STEP_TIMEOUT = 60.0;
constexpr double INSTRUCTION_TIMEOUT = 30.0;
constexpr double FINISH_TIMEOUT = 120.0;
constexpr double ATTACH_TIMEOUT = 30.0;
constexpr double ALIGNMENT_TIMEOUT = 120.0;
constexpr int DOS_MAX_LINE_STEPS = 20000;

static bool is_dos_project(const Server *server) {
    return server->has_project && project_is_dos(&server->project);
}

static bool refuse_dos(const Server *server, const char *what, Error *error) {
    if (is_dos_project(server)) {
        error_set(error, "%s nao existe na depuracao de DOS (.COM)", what);
        return true;
    }
    return false;
}

static Value *empty_object(Arena *arena) {
    return value_new_object(arena);
}

/* ------------------------------------------------------------------ the session */

/* Whether the program has started and not ended: breakpoints go straight into it. */
static bool is_live(Server *server) {
    if (server->has_gdb) {
        GdbState state = gdb_session_state(&server->gdb);
        return state != GDB_STATE_IDLE && state != GDB_STATE_EXITED;
    }
    if (server->has_dos) {
        DosSessionState state = atomic_load(&server->dos.state);
        return state != DOS_SESSION_IDLE && state != DOS_SESSION_EXITED;
    }
    return false;
}

static bool is_idle(Server *server) {
    return server->has_gdb ? gdb_session_state(&server->gdb) == GDB_STATE_IDLE
                           : atomic_load(&server->dos.state) == DOS_SESSION_IDLE;
}

static bool has_exited(Server *server) {
    return server->has_gdb ? gdb_session_state(&server->gdb) == GDB_STATE_EXITED
                           : atomic_load(&server->dos.state) == DOS_SESSION_EXITED;
}

static void send_simple_event(Server *server, const char *name, const char *key, Str text) {
    Arena arena;
    arena_init(&arena, 4096 + text.length);
    Value *event = value_new_object(&arena);
    protocol_set_string(event, &arena, "event", str_from_cstr(name));
    if (key != nullptr) {
        protocol_set_string(event, &arena, key, text);
    }
    server_send(server, event);
    arena_free(&arena);
}

/* gdb's events for the UI: the program's output, the DLLs loaded, the program running. */
static void on_gdb_event(void *context, const MiRecord *record) {
    Server *server = context;
    if (record->kind == MI_TARGET) {
        send_simple_event(server, "output", "text", record->text);
    } else if (record->kind == MI_NOTIFY && str_equal(record->class_name, STR_LIT("library-loaded"))) {
        const Value *name = value_object_get(record->data, STR_LIT("target-name"));
        if (name == nullptr || name->kind != VALUE_STRING || name->string.length == 0) {
            name = value_object_get(record->data, STR_LIT("id"));
        }
        send_simple_event(server, "library", "path",
                          name != nullptr && name->kind == VALUE_STRING ? name->string : (Str){ 0 });
    } else if (record->kind == MI_EXEC && str_equal(record->class_name, STR_LIT("running"))) {
        send_simple_event(server, "running", nullptr, (Str){ 0 });
    }
}

static bool new_console(Arena *arena) {
    Str value;
    return !process_environment_variable(arena, STR_LIT("ASMDBG_NEW_CONSOLE"), &value)
           || !str_equal(value, STR_LIT("0"));
}

static bool open_gdb_session(Server *server, Arena *arena, Error *error) {
    if (server->program.length == 0) {
        error_set(error, "escolha o executavel (Abrir executavel)");
        return false;
    }
    (void)workspace_toolchain_nasm(server, arena);       /* the toolchain's gdb and DLLs on PATH */
    Str host = file_join(arena, server->own_folder, STR_LIT("asmdbg-console-host.exe"));
    GdbSessionOptions options = {
        .program = server->program,
        .arguments = workspace_run_arguments(server),
        .working_directory = workspace_run_folder(server),
        .project = server_project(server),
        .new_console = new_console(arena),
        .console_host = file_exists(host) ? host : (Str){ 0 },
    };
    if (!gdb_session_open(&server->gdb, &options, error)) {
        return false;
    }
    gdb_session_set_listener(&server->gdb, on_gdb_event, server);
    mutex_lock(&server->session_lock);
    server->has_gdb = true;
    mutex_unlock(&server->session_lock);
    return true;
}

static bool ensure_session(Server *server, Arena *arena, Error *error) {
    if (server->is_session_stale
        || (server->has_gdb && gdb_session_program_changed(&server->gdb))) {
        /* The executable was rebuilt (or the run settings changed): gdb, the .asm map and
           every address of the session belong to the old build. */
        server_close_session(server);
    }
    if (server->has_gdb || server->has_dos) {
        return true;
    }
    if (is_dos_project(server)) {
        return dos_debugging_open_session(server, arena, error);
    }
    return open_gdb_session(server, arena, error);
}

/* Sets a breakpoint in the running session; a failure is logged, not returned. */
static Str insert_breakpoint(Server *server, Arena *arena, Str file, int line) {
    Str location = str_format(arena, "%.*s:%d", STR_PRINT(file), line);
    Error error;
    Str number = { 0 };
    bool is_set;
    if (server->has_gdb) {
        is_set = gdb_session_break_insert(&server->gdb, arena, location, false, (Str){ 0 }, &number,
                                          &error);
    } else {
        int id = 0;
        is_set = dos_session_break_insert(&server->dos, location, &id, &error);
        number = str_format(arena, "%d", id);
    }
    if (!is_set) {
        server_log(server, str_format(arena, "breakpoint %.*s:%d: %s", STR_PRINT(file_name_of(file)),
                                      line, error.message));
        return (Str){ 0 };
    }
    return str_copy(&server->arena, number);
}

/* ------------------------------------------------------------------ breakpoints */

static Value *breakpoint_value(Arena *arena, const ServerBreakpoint *breakpoint) {
    Value *object = value_new_object(arena);
    protocol_set_string(object, arena, "id", breakpoint->id);
    protocol_set_string(object, arena, "file", breakpoint->file);
    protocol_set_integer(object, arena, "line", breakpoint->line);
    protocol_set_string_or_null(object, arena, "gdb", breakpoint->gdb_number);
    return object;
}

bool debugging_break_set(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error) {
    Str file;
    int64_t line;
    if (!protocol_string(args, "file", &file, error) || !protocol_integer(args, "line", &line, error)) {
        return false;
    }
    ServerBreakpoint breakpoint = {
        .id = str_format(&server->arena, "%d", server->next_breakpoint++),
        .file = str_copy(&server->arena, file_full_path(arena, file)),
        .line = (int)line,
    };
    if (is_live(server)) {
        breakpoint.gdb_number = insert_breakpoint(server, arena, breakpoint.file, breakpoint.line);
    }
    *(ServerBreakpoint *)vec_push(&server->breakpoints) = breakpoint;
    *result = breakpoint_value(arena, &breakpoint);
    return true;
}

bool debugging_break_delete(Server *server, Arena *arena, const Value *args, Value **result,
                            Error *error) {
    Str id;
    if (!protocol_string(args, "id", &id, error)) {
        return false;
    }
    ServerBreakpoint *items = server->breakpoints.items;
    for (size_t i = 0; i < server->breakpoints.count; i++) {
        if (!str_equal(items[i].id, id)) {
            continue;
        }
        Str number = items[i].gdb_number;
        memmove(items + i, items + i + 1, (server->breakpoints.count - i - 1) * sizeof *items);
        server->breakpoints.count -= 1;
        if (number.length > 0 && (server->has_gdb || server->has_dos) && !has_exited(server)) {
            Error ignored;
            if (server->has_gdb) {
                (void)gdb_session_break_delete(&server->gdb, arena, number, &ignored);
            } else {
                dos_session_break_delete(&server->dos, number);
            }
        }
        break;
    }
    *result = empty_object(arena);
    protocol_set_string(*result, arena, "deleted", id);
    return true;
}

bool debugging_break_list(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                          Value **result, [[maybe_unused]] Error *error) {
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < server->breakpoints.count; i++) {
        value_array_push(list, breakpoint_value(arena, vec_at(&server->breakpoints, i)));
    }
    *result = empty_object(arena);
    protocol_set(*result, "breakpoints", list);
    return true;
}

/* ------------------------------------------------------------------ stops */

static Value *gdb_stop_value(Arena *arena, const GdbStop *stop) {
    Value *result = value_new_object(arena);
    protocol_set_string(result, arena, "reason", stop->reason);
    protocol_set_string_or_null(result, arena, "signal", stop->signal);
    protocol_set_string_or_null(result, arena, "meaning", stop->meaning);
    protocol_set_bool(result, arena, "exited", gdb_stop_exited(stop));
    protocol_set_bool(result, arena, "crashed", gdb_stop_crashed(stop));
    if (stop->has_exit_code) {
        protocol_set_integer(result, arena, "exit_code", stop->exit_code);
    } else {
        protocol_set_null(result, arena, "exit_code");
    }
    static const char *const EXTRAS[] = { "watch", "intbreak", "reverse" };
    for (size_t i = 0; stop->raw != nullptr && stop->raw->kind == VALUE_OBJECT && i < 3; i++) {
        Value *extra = value_object_get(stop->raw, str_from_cstr(EXTRAS[i]));
        if (extra != nullptr && extra->kind != VALUE_NULL) {
            protocol_set(result, EXTRAS[i], extra);
        }
    }
    return result;
}

static bool member_true(const Value *object, const char *key) {
    const Value *member = value_object_get(object, str_from_cstr(key));
    return member != nullptr && member->kind == VALUE_BOOL && member->boolean;
}

static bool state_value(Server *server, Arena *arena, Value **state, Error *error);
static bool explanation_value(Server *server, Arena *arena, Value **explanation, Error *error);

/* The answer to a command that ran the program: the stop, the state and, for a crash, the
   explanation. The UI also gets the stop (without the state) as an event. */
static bool after_stop(Server *server, Arena *arena, Value *stop, Value **result, Error *error) {
    Str reason = value_object_get(stop, STR_LIT("reason"))->string;
    if (!member_true(stop, "exited") && !str_equal(reason, STR_LIT("timeout"))
        && !str_equal(reason, STR_LIT("gdb-exited"))) {
        Value *state;
        if (!state_value(server, arena, &state, error)) {
            return false;
        }
        protocol_set(stop, "state", state);
        if (member_true(stop, "crashed")) {
            Value *explanation;
            if (!explanation_value(server, arena, &explanation, error)) {
                return false;
            }
            protocol_set(stop, "explanation", explanation);
        }
    }
    Value *event = value_new_object(arena);
    protocol_set_string(event, arena, "event", STR_LIT("stopped"));
    for (size_t i = 0; i < stop->members.count; i++) {
        const ValueMember *member = vec_at(&stop->members, i);
        if (!str_equal(member->key, STR_LIT("state"))) {
            value_object_set(event, member->key, member->value);
        }
    }
    server_send(server, event);
    *result = stop;
    return true;
}

/* ------------------------------------------------------------------ running */

typedef enum : uint8_t {
    RUN_RUN,
    RUN_START,
    RUN_CONTINUE,
    RUN_STEP,
    RUN_NEXT,
    RUN_STEP_INSTRUCTION,
    RUN_NEXT_INSTRUCTION,
    RUN_FINISH,
} RunCommand;

static bool is_stepping(RunCommand what) {
    return what == RUN_STEP || what == RUN_NEXT || what == RUN_STEP_INSTRUCTION
           || what == RUN_NEXT_INSTRUCTION;
}

static void insert_pending_breakpoints(Server *server, Arena *arena) {
    for (size_t i = 0; i < server->breakpoints.count; i++) {
        ServerBreakpoint *breakpoint = vec_at(&server->breakpoints, i);
        breakpoint->gdb_number = insert_breakpoint(server, arena, breakpoint->file, breakpoint->line);
    }
}

static bool run_gdb(Server *server, Arena *arena, RunCommand what, Value **result, Error *error) {
    GdbSession *session = &server->gdb;
    GdbStop stop;
    if (gdb_session_state(session) == GDB_STATE_IDLE) {
        if (!gdb_session_start(session, arena, START_TIMEOUT, &stop, error)) {
            return false;
        }
        bool has_ended = gdb_stop_exited(&stop) || gdb_stop_crashed(&stop);
        if (!has_ended) {
            insert_pending_breakpoints(server, arena);
        }
        if (what == RUN_START || has_ended || is_stepping(what)) {
            return after_stop(server, arena, gdb_stop_value(arena, &stop), result, error);
        }
        GdbStop hit;
        if (gdb_session_breakpoint_stop(session, arena, &stop, &hit)) {
            return after_stop(server, arena, gdb_stop_value(arena, &hit), result, error);
        }
        what = RUN_CONTINUE;
    }
    if (gdb_session_state(session) == GDB_STATE_EXITED) {
        error_set(error, "o programa terminou; use Executar para reiniciar");
        return false;
    }
    bool is_done;
    switch (what) {
    case RUN_STEP:
    case RUN_NEXT:
        is_done = gdb_session_step_line(session, arena, what == RUN_STEP, STEP_TIMEOUT, &stop, error);
        break;
    case RUN_STEP_INSTRUCTION:
        is_done = gdb_session_execute(session, arena, GDB_STEP_INSTRUCTION, INSTRUCTION_TIMEOUT, &stop,
                                      error);
        break;
    case RUN_NEXT_INSTRUCTION:
        is_done = gdb_session_execute(session, arena, GDB_NEXT_INSTRUCTION, INSTRUCTION_TIMEOUT, &stop,
                                      error);
        break;
    case RUN_FINISH:
        is_done = gdb_session_finish_asm(session, arena, FINISH_TIMEOUT, &stop, error);
        break;
    default:
        /* Continuing has no time limit: a game can run for hours until a breakpoint or Stop. */
        is_done = gdb_session_execute(session, arena, GDB_CONTINUE, GDB_WAIT_FOREVER, &stop, error);
        break;
    }
    return is_done && after_stop(server, arena, gdb_stop_value(arena, &stop), result, error);
}

static bool run_dos(Server *server, Arena *arena, RunCommand what, Value **result, Error *error) {
    DosSession *session = &server->dos;
    DosStop stop;
    if (atomic_load(&session->state) == DOS_SESSION_IDLE) {
        if (!dos_session_start(session, &stop, error)) {
            return false;
        }
        Value *value = dos_debugging_stop(arena, &stop);
        bool has_ended = member_true(value, "exited") || member_true(value, "crashed");
        if (!has_ended) {
            insert_pending_breakpoints(server, arena);
        }
        if (what == RUN_START || has_ended || is_stepping(what)) {
            return after_stop(server, arena, value, result, error);
        }
        DosStop hit;
        if (dos_session_breakpoint_stop(session, &stop, &hit)) {
            return after_stop(server, arena, dos_debugging_stop(arena, &hit), result, error);
        }
        what = RUN_CONTINUE;
    }
    if (atomic_load(&session->state) == DOS_SESSION_EXITED) {
        error_set(error, "o programa terminou; use Executar para reiniciar");
        return false;
    }
    bool is_done;
    switch (what) {
    case RUN_STEP:
    case RUN_NEXT:
        is_done = dos_session_step_line(session, what == RUN_STEP, DOS_MAX_LINE_STEPS, &stop, error);
        break;
    case RUN_STEP_INSTRUCTION:
        is_done = dos_session_step_instruction(session, &stop, error);
        break;
    case RUN_NEXT_INSTRUCTION:
        is_done = dos_session_next_instruction(session, &stop, error);
        break;
    case RUN_FINISH:
        is_done = dos_session_finish(session, &stop, error);
        break;
    default:
        is_done = dos_session_continue(session, &stop, error);
        break;
    }
    return is_done && after_stop(server, arena, dos_debugging_stop(arena, &stop), result, error);
}

static bool execute(Server *server, Arena *arena, RunCommand what, Value **result, Error *error) {
    if ((what == RUN_RUN || what == RUN_START) && (server->has_gdb || server->has_dos)
        && !is_idle(server)) {
        server_close_session(server);
    }
    if (!ensure_session(server, arena, error)) {
        return false;
    }
    return server->has_gdb ? run_gdb(server, arena, what, result, error)
                           : run_dos(server, arena, what, result, error);
}

bool debugging_run(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                   Value **result, Error *error) {
    return execute(server, arena, RUN_RUN, result, error);
}

bool debugging_start(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                     Value **result, Error *error) {
    return execute(server, arena, RUN_START, result, error);
}

bool debugging_continue(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                        Value **result, Error *error) {
    return execute(server, arena, RUN_CONTINUE, result, error);
}

bool debugging_step(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                    Value **result, Error *error) {
    return execute(server, arena, RUN_STEP, result, error);
}

bool debugging_next(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                    Value **result, Error *error) {
    return execute(server, arena, RUN_NEXT, result, error);
}

bool debugging_step_instruction(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                                Value **result, Error *error) {
    return execute(server, arena, RUN_STEP_INSTRUCTION, result, error);
}

bool debugging_next_instruction(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                                Value **result, Error *error) {
    return execute(server, arena, RUN_NEXT_INSTRUCTION, result, error);
}

bool debugging_finish(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                      Value **result, Error *error) {
    return execute(server, arena, RUN_FINISH, result, error);
}

bool debugging_back(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error) {
    if (!server->has_dos || !is_live(server)) {
        error_set(error, "voltar no tempo so existe com um programa DOS parado na depuracao");
        return false;
    }
    Str what = protocol_optional_string(args, "what", STR_LIT("line"));
    DosStop stop;
    bool is_done;
    if (str_equal(what, STR_LIT("stepi"))) {
        is_done = dos_session_reverse_step_instruction(&server->dos, &stop, error);
    } else if (str_equal(what, STR_LIT("line"))) {
        is_done = dos_session_reverse_step_line(&server->dos, &stop, error);
    } else if (str_equal(what, STR_LIT("cont"))) {
        is_done = dos_session_reverse_continue(&server->dos, &stop, error);
    } else {
        error_set(error, "voltar: use stepi, line ou cont (veio %.*s)", STR_PRINT(what));
        return false;
    }
    return is_done && after_stop(server, arena, dos_debugging_stop(arena, &stop), result, error);
}

bool debugging_kill(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                    Value **result, [[maybe_unused]] Error *error) {
    server_close_session(server);
    Value *event = value_new_object(arena);
    protocol_set_string(event, arena, "event", STR_LIT("stopped"));
    protocol_set_string(event, arena, "reason", STR_LIT("killed"));
    protocol_set_bool(event, arena, "exited", true);
    server_send(server, event);
    *result = empty_object(arena);
    return true;
}

bool debugging_interrupt(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                         Value **result, Error *error) {
    mutex_lock(&server->session_lock);
    bool is_done = true;
    if (server->has_gdb) {
        is_done = gdb_session_interrupt(&server->gdb, error);
    } else if (server->has_dos) {
        dos_session_interrupt(&server->dos);
    }
    mutex_unlock(&server->session_lock);
    *result = empty_object(arena);
    return is_done;
}

static bool is_running(Server *server) {
    return server->has_gdb ? gdb_session_state(&server->gdb) == GDB_STATE_RUNNING
                           : server->has_dos && atomic_load(&server->dos.state) == DOS_SESSION_RUNNING;
}

void debugging_urgent_kill(Server *server) {
    mutex_lock(&server->session_lock);
    if ((server->has_gdb || server->has_dos) && is_running(server)) {
        Error ignored;
        if (server->has_gdb) {
            (void)gdb_session_interrupt(&server->gdb, &ignored);
        } else {
            dos_session_interrupt(&server->dos);
        }
        for (int i = 0; i < 20 && is_running(server); i++) {
            clock_sleep(0.05);
        }
        if (is_running(server)) {
            if (server->has_gdb) {
                (void)gdb_session_terminate_program(&server->gdb);
            } else {
                dos_session_interrupt(&server->dos);
            }
        }
    }
    mutex_unlock(&server->session_lock);
}

bool debugging_align_check(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                           Value **result, Error *error) {
    if (refuse_dos(server, "a checagem de alinhamento", error)) {
        return false;
    }
    server_close_session(server);
    if (!ensure_session(server, arena, error)) {
        return false;
    }
    GdbAlignmentChecker checker;
    GdbStop stop;
    if (!gdb_align_init(&checker, &server->gdb, arena, 3, error)
        || !gdb_align_run(&checker, arena, ALIGNMENT_TIMEOUT, &stop, error)
        || !after_stop(server, arena, gdb_stop_value(arena, &stop), result, error)) {
        return false;
    }
    Value *violations = value_new_array(arena);
    for (size_t i = 0; i < checker.violations.count; i++) {
        const GdbViolation *violation = vec_at(&checker.violations, i);
        Value *entry = value_new_object(arena);
        protocol_set_string(entry, arena, "kind",
                            violation->kind == GDB_PROBE_ENTRY ? STR_LIT("entry") : STR_LIT("call"));
        protocol_set_string(entry, arena, "file", violation->file);
        protocol_set_integer(entry, arena, "line", violation->line);
        protocol_set_string(entry, arena, "func", violation->function);
        protocol_set_integer(entry, arena, "rsp_mod16", (int64_t)(violation->rsp % 16));
        protocol_set_string_or_null(entry, arena, "target", violation->target);
        protocol_set(entry, "chain", protocol_string_array(arena, &violation->chain));
        Str path = server->has_project
                       ? file_full_path(arena, file_join(arena, server->project.root, violation->file))
                       : violation->file;
        protocol_set_string(entry, arena, "path", path);
        value_array_push(violations, entry);
    }
    protocol_set(*result, "violations", violations);
    protocol_set_string(*result, arena, "report", gdb_align_report(arena, &checker));
    return true;
}

bool debugging_attach(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error) {
    int64_t pid;
    if (!protocol_integer(args, "pid", &pid, error)) {
        return false;
    }
    if (refuse_dos(server, "anexar a um processo", error) || !ensure_session(server, arena, error)) {
        return false;
    }
    GdbSession *session = &server->gdb;
    MiRecord answer;
    if (!gdb_session_command(session, arena, str_format(arena, "-target-attach %lld", (long long)pid),
                             ATTACH_TIMEOUT, &answer, error)) {
        return false;
    }
    GdbStop stop;
    gdb_session_wait_stop(session, arena, ATTACH_TIMEOUT, &stop);
    mutex_lock(&session->lock);
    session->state = GDB_STATE_STOPPED;
    mutex_unlock(&session->lock);
    gdb_session_resolve_map(session, arena);
    return after_stop(server, arena, gdb_stop_value(arena, &stop), result, error);
}

/* ------------------------------------------------------------------ the state after a stop */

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

static Value *register_list(Server *server, Arena *arena, const Vec *registers) {
    static const char *const NAMES[] = { "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp", "r8",
                                         "r9", "r10", "r11", "r12", "r13", "r14", "r15", "rip",
                                         "eflags" };
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        uint64_t value;
        if (!gdb_register_value(registers, NAMES[i], &value)) {
            continue;
        }
        Str name = str_from_cstr(NAMES[i]);
        uint64_t before;
        Value *entry = value_new_object(arena);
        protocol_set_string(entry, arena, "name", name);
        protocol_set_unsigned(entry, arena, "value", value);
        protocol_set_bool(entry, arena, "changed", was_register(server, name, &before) && before != value);
        value_array_push(list, entry);
    }
    Vec now;
    vec_init(&now, &server->registers_arena, sizeof(GdbRegister));
    for (size_t i = 0; i < registers->count; i++) {
        const GdbRegister *known = vec_at(registers, i);
        *(GdbRegister *)vec_push(&now) = (GdbRegister){ str_copy(&server->registers_arena, known->name),
                                                        known->value };
    }
    server->previous_registers = now;
    return list;
}

/* The whole xmm registers (`xmm` above has only the floats of the first eight). */
static Value *vector_list(Vec vectors, Arena *arena) {
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < vectors.count; i++) {
        const GdbVectorRegister *vector = vec_at(&vectors, i);
        Value *entry = value_new_object(arena);
        protocol_set_string(entry, arena, "name", str_format(arena, "xmm%d", vector->number));
        protocol_set_string(entry, arena, "hex", vector->hex);
        value_array_push(list, entry);
    }
    return list;
}

static Str line_place(Arena *arena, const NasmSourceLine *line) {
    return str_format(arena, "%.*s:%d", STR_PRINT(file_name_of(line->file)), line->line);
}

/* The qwords from RSP up, with their alignment and the return addresses of the frames. */
static Value *stack_view(Server *server, Arena *arena, uint64_t rsp, const Vec *frames) {
    GdbSession *session = &server->gdb;
    Value *stack = value_new_array(arena);
    Str raw = { 0 };
    if (!gdb_session_read_memory(session, arena, rsp, 24 * 8, &raw)) {
        raw = (Str){ 0 };
    }
    const GdbFrame *current = frames->count > 0 ? vec_at(frames, 0) : nullptr;
    for (size_t k = 0; k < raw.length / 8; k++) {
        uint64_t address = rsp + 8 * k;
        uint64_t value = 0;
        memcpy(&value, raw.data + 8 * k, 8);
        Str owner = current != nullptr
                        ? str_format(arena, "#%d %.*s", current->level,
                                     STR_PRINT(current->function.length > 0 ? current->function : STR_LIT("?")))
                        : STR_LIT("#0 ?");
        Str note = { 0 };
        const GdbFrame *returned = nullptr;
        for (size_t f = 1; f < frames->count; f++) {
            const GdbFrame *frame = vec_at(frames, f);
            returned = frame->address == value ? frame : returned;
        }
        if (returned != nullptr) {
            note = str_format(arena, "retorno para %.*s (%.*s)",
                              STR_PRINT(returned->function.length > 0 ? returned->function : STR_LIT("?")),
                              STR_PRINT(gdb_frame_where(arena, returned)));
            current = returned;
        } else {
            const NasmSourceLine *line = gdb_session_asm_line(session, value);
            if (line != nullptr) {
                note = str_format(arena, "aponta para codigo %.*s", STR_PRINT(line_place(arena, line)));
            }
        }
        Value *entry = value_new_object(arena);
        protocol_set_unsigned(entry, arena, "addr", address);
        protocol_set_unsigned(entry, arena, "value", value);
        protocol_set_bool(entry, arena, "aligned16", address % 16 == 0);
        protocol_set_string(entry, arena, "note", note);
        protocol_set_string(entry, arena, "frame", owner);
        value_array_push(stack, entry);
    }
    return stack;
}

static Value *frame_list(Arena *arena, const Vec *frames) {
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < frames->count; i++) {
        const GdbFrame *frame = vec_at(frames, i);
        Value *entry = value_new_object(arena);
        protocol_set_integer(entry, arena, "level", frame->level);
        protocol_set_unsigned(entry, arena, "addr", frame->address);
        protocol_set_string_or_null(entry, arena, "func", frame->function);
        protocol_set_string(entry, arena, "where", gdb_frame_where(arena, frame));
        if (frame->asm_line != nullptr) {
            protocol_set_string(entry, arena, "file", frame->asm_line->file);
            protocol_set_integer(entry, arena, "line", frame->asm_line->line);
        } else if (frame->file.length > 0) {
            protocol_set_string(entry, arena, "file", frame->file);
            protocol_set_integer(entry, arena, "line", frame->line);
        }
        value_array_push(list, entry);
    }
    return list;
}

static Value *disassembly_near(Server *server, Arena *arena, uint64_t pc) {
    Value *list = value_new_array(arena);
    Vec instructions;
    Error ignored;
    if (!gdb_session_disassemble(&server->gdb, arena, pc > 32 ? pc - 32 : 0, pc + 48, &instructions,
                                 &ignored)) {
        return list;
    }
    for (size_t i = 0; i < instructions.count; i++) {
        const GdbInstruction *instruction = vec_at(&instructions, i);
        const NasmSourceLine *line = gdb_session_asm_line(&server->gdb, instruction->address);
        Value *entry = value_new_object(arena);
        protocol_set_unsigned(entry, arena, "addr", instruction->address);
        protocol_set_string(entry, arena, "text", instruction->text);
        protocol_set_bool(entry, arena, "current", instruction->address == pc);
        protocol_set_string(entry, arena, "src", line != nullptr ? line_place(arena, line) : (Str){ 0 });
        value_array_push(list, entry);
    }
    return list;
}

/* Whether the crash is an SSE access to a misaligned address. */
static bool is_misaligned(Server *server, Arena *arena, uint64_t pc, const Vec *registers) {
    GdbStop stop;
    Str instruction;
    uint64_t address;
    return gdb_session_last_stop(&server->gdb, &stop) && gdb_stop_crashed(&stop)
           && gdb_session_instruction_at(&server->gdb, arena, pc, &instruction)
           && instruction.length > 0 && gdb_needs_alignment16(arena, instruction)
           && gdb_effective_address(instruction, registers, &address) && address % 16 != 0;
}

static bool gdb_state(Server *server, Arena *arena, Value **state, Error *error) {
    GdbSession *session = &server->gdb;
    Vec registers;
    Vec frames;
    if (!gdb_session_registers(session, arena, &registers, error)) {
        return false;
    }
    Value *register_values = register_list(server, arena, &registers);
    Value *xmm = value_new_array(arena);
    for (int k = 0; k < 8; k++) {
        double floats[4];
        int count = gdb_session_xmm(session, arena, k, floats);
        if (count < 0) {
            continue;
        }
        Value *entry = value_new_object(arena);
        protocol_set_string(entry, arena, "name", str_format(arena, "xmm%d", k));
        Value *values = value_new_array(arena);
        for (int i = 0; i < count; i++) {
            value_array_push(values, value_new_float(arena, floats[i]));
        }
        protocol_set(entry, "floats", values);
        value_array_push(xmm, entry);
    }
    Value *vectors = vector_list(gdb_session_vectors(session, arena), arena);
    uint64_t pc = 0;
    bool has_pc = gdb_register_value(&registers, "rip", &pc);
    Value *location = value_new_null(arena);
    const NasmSourceLine *line = has_pc ? gdb_session_asm_line(session, pc) : nullptr;
    if (line != nullptr) {
        location = value_new_object(arena);
        protocol_set_string(location, arena, "file", line->file);
        protocol_set_integer(location, arena, "line", line->line);
        protocol_set_string(location, arena, "text", line->text);
        protocol_set_bool(location, arena, "asm", true);
    }
    if (!gdb_session_full_backtrace(session, arena, 32, &frames, error)) {
        return false;
    }
    if (line == nullptr && frames.count > 0) {
        const GdbFrame *top = vec_at(&frames, 0);
        Str file = top->asm_line != nullptr ? top->asm_line->file : top->file;
        int number = top->asm_line != nullptr ? top->asm_line->line : top->line;
        if (file.length > 0) {
            location = value_new_object(arena);
            protocol_set_string(location, arena, "file", file);
            protocol_set_integer(location, arena, "line", number);
            protocol_set_bool(location, arena, "asm", false);
        }
    }
    uint64_t rsp = 0;
    bool has_rsp = gdb_register_value(&registers, "rsp", &rsp);
    *state = value_new_object(arena);
    protocol_set_bool(*state, arena, "running", true);
    protocol_set_bool(*state, arena, "misaligned", has_pc && is_misaligned(server, arena, pc, &registers));
    protocol_set(*state, "registers", register_values);
    protocol_set(*state, "xmm", xmm);
    protocol_set(*state, "vectors", vectors);
    if (has_pc) {
        protocol_set_unsigned(*state, arena, "pc", pc);
    } else {
        protocol_set_null(*state, arena, "pc");
    }
    protocol_set(*state, "location", location);
    protocol_set(*state, "frames", frame_list(arena, &frames));
    protocol_set(*state, "disassembly", has_pc ? disassembly_near(server, arena, pc) : value_new_array(arena));
    if (has_rsp) {
        protocol_set_unsigned(*state, arena, "rsp", rsp);
        protocol_set_integer(*state, arena, "rsp_mod16", (int64_t)(rsp % 16));
        protocol_set(*state, "stack", stack_view(server, arena, rsp, &frames));
    } else {
        protocol_set_null(*state, arena, "rsp");
        protocol_set_null(*state, arena, "rsp_mod16");
        protocol_set(*state, "stack", value_new_array(arena));
    }
    return true;
}

static bool state_value(Server *server, Arena *arena, Value **state, Error *error) {
    if ((!server->has_gdb && !server->has_dos) || is_idle(server) || has_exited(server)) {
        *state = value_new_object(arena);
        protocol_set_bool(*state, arena, "running", false);
        return true;
    }
    return server->has_dos ? dos_debugging_state(server, arena, state, error)
                           : gdb_state(server, arena, state, error);
}

bool debugging_state(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                     Value **result, Error *error) {
    return state_value(server, arena, result, error);
}

static bool explanation_value(Server *server, Arena *arena, Value **explanation, Error *error) {
    if (server->has_dos) {
        if (!server->dos.has_last_stop) {
            error_set(error, "nada para explicar");
            return false;
        }
        return dos_debugging_explain(server, arena, explanation, error);
    }
    GdbStop stop;
    if (!server->has_gdb || !gdb_session_last_stop(&server->gdb, &stop)) {
        error_set(error, "nada para explicar");
        return false;
    }
    GdbExplanation found;
    if (!gdb_explain(&server->gdb, arena, &stop, &found, error)) {
        return false;
    }
    *explanation = value_new_object(arena);
    protocol_set_string(*explanation, arena, "text", gdb_explanation_text(arena, &found));
    protocol_set_string_or_null(*explanation, arena, "cause", found.cause);
    if (found.has_address) {
        protocol_set_unsigned(*explanation, arena, "address", found.address);
    } else {
        protocol_set_null(*explanation, arena, "address");
    }
    protocol_set_string_or_null(*explanation, arena, "instruction", found.instruction);
    Value *findings = value_new_array(arena);
    for (size_t i = 0; i < found.related_findings.count; i++) {
        const Finding *finding = *(const Finding **)vec_at(&found.related_findings, i);
        Value *entry = value_new_object(arena);
        protocol_set_string(entry, arena, "file", finding->location.file);
        protocol_set_integer(entry, arena, "line", finding->location.line);
        protocol_set_string(entry, arena, "id", str_from_cstr(finding->rule->id));
        value_array_push(findings, entry);
    }
    protocol_set(*explanation, "findings", findings);
    return true;
}

bool debugging_explain(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                       Value **result, Error *error) {
    return explanation_value(server, arena, result, error);
}

/* ------------------------------------------------------------------ memory and symbols */

static Str read_memory(Server *server, Arena *arena, uint64_t address, size_t size) {
    if (server->has_gdb) {
        Str bytes;
        return gdb_session_read_memory(&server->gdb, arena, address, size, &bytes) ? bytes : (Str){ 0 };
    }
    char *buffer = arena_alloc(arena, size + 1);
    size_t copied = 0;
    return dos_session_read_memory(&server->dos, (uint32_t)address, buffer, size, &copied)
               ? (Str){ buffer, copied }
               : (Str){ 0 };
}

static bool parse_address(const Value *value, uint64_t *address, Error *error) {
    if (value != nullptr && value->kind == VALUE_INTEGER) {
        *address = (uint64_t)value->integer;
        return true;
    }
    if (value != nullptr && value->kind == VALUE_STRING && value->string.length > 0
        && value->string.length < 64) {
        char text[64];
        memcpy(text, value->string.data, value->string.length);
        text[value->string.length] = '\0';
        char *end;
        *address = strtoull(text, &end, 0);
        if (*end == '\0') {
            return true;
        }
    }
    error_set(error, value == nullptr ? "falta o argumento 'addr'" : "endereco invalido");
    return false;
}

bool debugging_memory(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error) {
    uint64_t address;
    bool has_size;
    int64_t size = 256;
    if (!parse_address(protocol_value(args, "addr"), &address, error)
        || !protocol_optional_integer(args, "size", &has_size, &size, error)
        || !ensure_session(server, arena, error)) {
        return false;
    }
    Str bytes = read_memory(server, arena, address, has_size ? (size_t)size : 256);
    *result = empty_object(arena);
    protocol_set_unsigned(*result, arena, "addr", address);
    protocol_set_string(*result, arena, "hex", protocol_hex(arena, bytes));
    return true;
}

static const NasmSymbolTable *session_tables(const Server *server, size_t *count) {
    if (server->has_gdb) {
        *count = server->gdb.table_count;
        return server->gdb.tables;
    }
    *count = server->has_dos_program ? server->dos_program.table_count : 0;
    return server->has_dos_program ? server->dos_program.tables : nullptr;
}

static uint64_t little_endian(Str bytes) {
    uint64_t value = 0;
    for (size_t i = bytes.length; i-- > 0;) {
        value = (value << 8) | (unsigned char)bytes.data[i];
    }
    return value;
}

static double float_of(Str bytes) {
    if (bytes.length == 4) {
        float number;
        memcpy(&number, bytes.data, 4);
        return number;
    }
    double number;
    memcpy(&number, bytes.data, 8);
    return number;
}

static Value *struc_items(Arena *arena, const NasmStruc *layout, Str data) {
    Value *items = value_new_array(arena);
    for (size_t base = 0; layout->size > 0 && base + (size_t)layout->size <= data.length;
         base += (size_t)layout->size) {
        for (size_t f = 0; f < layout->fields.count && items->items.count < 1024; f++) {
            const NasmField *field = vec_at(&layout->fields, f);
            size_t start = base + (size_t)field->offset;
            size_t end = start + (size_t)field->size;
            Str chunk = str_slice(data, start < data.length ? start : data.length,
                                  end < data.length ? end : data.length);
            uint64_t value = little_endian(chunk);
            Value *entry = value_new_object(arena);
            protocol_set_integer(entry, arena, "offset", (int64_t)start);
            protocol_set_string(entry, arena, "label",
                                str_format(arena, "[%zu].%.*s", base / (size_t)layout->size,
                                           STR_PRINT(field->name)));
            bool has_float = field->size == 4 && chunk.length == 4;
            double number = has_float ? float_of(chunk) : 0.0;
            if (has_float && (number < 0 ? -number : number) < 1e7 && value > 0x00800000) {
                protocol_set_string(entry, arena, "value",
                                    str_format(arena, "%llu (%.6g se float)", (unsigned long long)value, number));
            } else {
                protocol_set_unsigned(entry, arena, "value", value);
            }
            if (has_float) {
                protocol_set(entry, "float", value_new_float(arena, number));
            } else {
                protocol_set_null(entry, arena, "float");
            }
            value_array_push(items, entry);
        }
    }
    return items;
}

bool debugging_symbol(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error) {
    Str name;
    if (!protocol_string(args, "name", &name, error) || !ensure_session(server, arena, error)) {
        return false;
    }
    Str struc = protocol_optional_string(args, "struc", (Str){ 0 });
    uint64_t address = 0;
    uint32_t dos_address = 0;
    bool is_known = server->has_gdb ? gdb_session_symbol_address(&server->gdb, arena, name, &address)
                                    : dos_session_symbol_address(&server->dos, name, &dos_address);
    if (!is_known) {
        error_set(error, "simbolo %.*s nao encontrado", STR_PRINT(name));
        return false;
    }
    address = server->has_gdb ? address : dos_address;
    int64_t size = 8;
    int64_t unit = 8;
    bool is_float = false;
    size_t table_count;
    const NasmSymbolTable *tables = session_tables(server, &table_count);
    for (size_t t = 0; t < table_count; t++) {
        const NasmSymbol *symbol = map_get(&tables[t].symbols, name);
        if (symbol == nullptr || symbol->kind != NASM_SYMBOL_LABEL) {
            continue;
        }
        size = symbol->has_size && symbol->size != 0 ? symbol->size : 8;
        unit = symbol->unit != 0 ? symbol->unit : 1;
        const NasmStatement *statement = vec_at(&tables[t].statements, symbol->statement);
        for (size_t i = 0; statement->op.kind == NASM_OP_DATA && i < statement->op.item_count; i++) {
            is_float = is_float || statement->op.items[i].kind == NASM_ITEM_FLOAT;
        }
        break;
    }
    Str data = read_memory(server, arena, address, (size_t)(size < 4096 ? size : 4096));
    const NasmStruc *layout = nullptr;
    if (struc.length > 0 && table_count > 0) {
        for (size_t t = 0; t < table_count && layout == nullptr; t++) {
            layout = map_get(&tables[t].strucs, struc);
        }
        if (layout == nullptr) {
            error_set(error, "struc %.*s nao encontrado", STR_PRINT(struc));
            return false;
        }
    }
    *result = empty_object(arena);
    protocol_set_string(*result, arena, "name", name);
    protocol_set_unsigned(*result, arena, "addr", address);
    protocol_set_integer(*result, arena, "size", size);
    if (layout != nullptr) {
        protocol_set_integer(*result, arena, "unit", layout->size);
        protocol_set_string(*result, arena, "kind", str_format(arena, "struc %.*s", STR_PRINT(struc)));
        protocol_set_string(*result, arena, "hex", protocol_hex(arena, data));
        protocol_set(*result, "items", struc_items(arena, layout, data));
        return true;
    }
    Value *items = value_new_array(arena);
    for (size_t k = 0; k + (size_t)unit <= data.length && items->items.count < 512; k += (size_t)unit) {
        Str chunk = str_slice(data, k, k + (size_t)unit);
        Value *entry = value_new_object(arena);
        protocol_set_integer(entry, arena, "offset", (int64_t)k);
        if (is_float && (unit == 4 || unit == 8)) {
            protocol_set(entry, "value", value_new_float(arena, float_of(chunk)));
        } else {
            protocol_set_unsigned(entry, arena, "value", little_endian(chunk));
        }
        value_array_push(items, entry);
    }
    protocol_set_integer(*result, arena, "unit", unit);
    protocol_set_string(*result, arena, "kind", is_float ? STR_LIT("float") : STR_LIT("int"));
    protocol_set_string(*result, arena, "hex", protocol_hex(arena, data));
    protocol_set(*result, "items", items);
    return true;
}

bool debugging_evaluate(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error) {
    Str expression;
    Str value;
    if (!protocol_string(args, "expr", &expression, error) || !ensure_session(server, arena, error)) {
        return false;
    }
    bool is_done = server->has_gdb ? gdb_session_evaluate(&server->gdb, arena, expression, &value, error)
                                   : dos_session_evaluate(&server->dos, arena, expression, &value, error);
    if (!is_done) {
        return false;
    }
    *result = empty_object(arena);
    protocol_set_string(*result, arena, "value", value);
    return true;
}

bool debugging_console(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error) {
    Str command;
    Str text;
    if (!protocol_string(args, "command", &command, error) || refuse_dos(server, "o console do gdb", error)
        || !ensure_session(server, arena, error)
        || !gdb_session_console(&server->gdb, arena, command, &text, error)) {
        return false;
    }
    *result = empty_object(arena);
    protocol_set_string(*result, arena, "text", text);
    return true;
}

bool debugging_libraries(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                         Value **result, [[maybe_unused]] Error *error) {
    Value *list = value_new_array(arena);
    Vec libraries;
    vec_init(&libraries, arena, sizeof(GdbLibrary));
    if (server->has_gdb) {
        libraries = gdb_session_libraries(&server->gdb, arena);
    }
    for (size_t i = 0; i < libraries.count; i++) {
        const GdbLibrary *library = vec_at(&libraries, i);
        Value *ranges = value_new_array(arena);
        for (size_t r = 0; r < library->ranges.count; r++) {
            const GdbRange *range = vec_at(&library->ranges, r);
            Value *pair = value_new_array(arena);
            value_array_push(pair, value_new_unsigned(arena, range->from));
            value_array_push(pair, value_new_unsigned(arena, range->to));
            value_array_push(ranges, pair);
        }
        Value *entry = value_new_object(arena);
        protocol_set_string(entry, arena, "path", library->path);
        protocol_set(entry, "ranges", ranges);
        value_array_push(list, entry);
    }
    *result = empty_object(arena);
    protocol_set(*result, "libraries", list);
    return true;
}

/* ------------------------------------------------------------------ watchpoints */

/* The DOS session, or none when the program is not built yet (the request is kept and
   applies from the next run). */
static bool dos_session_or_none(Server *server, Arena *arena, bool *has_session, Error *error) {
    if (ensure_session(server, arena, error)) {
        *has_session = true;
        return true;
    }
    *has_session = false;
    return server->program.length > 0 && !file_exists(server->program);
}

static bool watch_dos(Server *server, Arena *arena, const Value *args, Value **result,
                      Error *error) {
    Str symbol;
    if (!protocol_string(args, "symbol", &symbol, error)) {
        return false;
    }
    Str field = protocol_optional_string(args, "field", (Str){ 0 });
    Str kind = protocol_optional_string(args, "kind", STR_LIT("write"));
    /* symbol = place[,size] (a symbol, 0xB8000 or SSSS:OOOO); field = the size */
    Str expression = field.length > 0 ? str_format(arena, "%.*s:%.*s", STR_PRINT(symbol), STR_PRINT(field))
                                      : symbol;
    Str size = str_trim(field);
    bool is_number = size.length > 0;
    for (size_t i = 0; i < size.length; i++) {
        is_number = is_number && size.data[i] >= '0' && size.data[i] <= '9';
    }
    size_t colon;
    if (is_number && !str_find(symbol, STR_LIT(":"), &colon)) {
        expression = str_format(arena, "%.*s,%.*s", STR_PRINT(symbol), STR_PRINT(size));
    }
    bool has_session;
    if (!dos_session_or_none(server, arena, &has_session, error)) {
        return false;
    }
    Str id = str_format(&server->arena, "%d", server->next_breakpoint);
    ServerDosWatch watch = { id, str_copy(&server->arena, expression), str_copy(&server->arena, kind), 0 };
    *result = empty_object(arena);
    protocol_set_string(*result, arena, "number", id);
    if (!has_session) {
        server->next_breakpoint += 1;
        *(ServerDosWatch *)vec_push(&server->dos_watches) = watch;
        protocol_set_string(*result, arena, "expr",
                            str_format(arena, "%.*s (%.*s; confere ao executar)", STR_PRINT(expression),
                                       STR_PRINT(kind)));
        return true;
    }
    if (!dos_session_watch(&server->dos, expression, kind, &watch.session_id, error)) {
        return false;
    }
    server->next_breakpoint += 1;
    *(ServerDosWatch *)vec_push(&server->dos_watches) = watch;
    for (size_t i = 0; i < server->dos.watches.count; i++) {
        const DosSessionWatch *known = vec_at(&server->dos.watches, i);
        if (known->id == watch.session_id) {
            protocol_set_string(*result, arena, "expr",
                                str_format(arena, "%.*s (%.*s, %u bytes, %.*s)", STR_PRINT(known->expression),
                                           STR_PRINT(dos_session_seg_off(&server->dos, known->start)),
                                           known->size, STR_PRINT(kind)));
        }
    }
    return true;
}

bool debugging_watch(Server *server, Arena *arena, const Value *args, Value **result,
                     Error *error) {
    if (is_dos_project(server)) {
        return watch_dos(server, arena, args, result, error);
    }
    Str symbol;
    if (!protocol_string(args, "symbol", &symbol, error) || !ensure_session(server, arena, error)) {
        return false;
    }
    Str number;
    Str expression;
    if (!gdb_watch_symbol(&server->gdb, arena, symbol, protocol_optional_string(args, "field", (Str){ 0 }),
                          protocol_optional_string(args, "kind", STR_LIT("write")), &number, &expression,
                          error)) {
        return false;
    }
    *result = empty_object(arena);
    protocol_set_string(*result, arena, "number", number);
    protocol_set_string(*result, arena, "expr", expression);
    return true;
}

bool debugging_watch_delete(Server *server, Arena *arena, const Value *args, Value **result,
                            Error *error) {
    Str id;
    if (!protocol_string(args, "id", &id, error)) {
        return false;
    }
    ServerDosWatch *items = server->dos_watches.items;
    for (size_t i = 0; i < server->dos_watches.count; i++) {
        if (!str_equal(items[i].id, id)) {
            continue;
        }
        if (items[i].session_id != 0 && server->has_dos) {
            dos_session_watch_delete(&server->dos, items[i].session_id);
        }
        memmove(items + i, items + i + 1, (server->dos_watches.count - i - 1) * sizeof *items);
        server->dos_watches.count -= 1;
        break;
    }
    *result = empty_object(arena);
    protocol_set_string(*result, arena, "deleted", id);
    return true;
}

bool debugging_int_break(Server *server, Arena *arena, const Value *args, Value **result,
                         Error *error) {
    int64_t number;
    bool has_ah;
    int64_t ah = -1;
    if (!protocol_integer(args, "int", &number, error)
        || !protocol_optional_integer(args, "ah", &has_ah, &ah, error)) {
        return false;
    }
    if (!is_dos_project(server)) {
        error_set(error, "breakpoint de interrupcao so existe na depuracao de DOS (.COM)");
        return false;
    }
    bool has_session;
    if (!dos_session_or_none(server, arena, &has_session, error)) {
        return false;
    }
    ServerDosIntBreak brk = { .number = (int)number, .ah = has_ah ? (int)ah : -1 };
    if (has_session && !dos_session_int_break(&server->dos, brk.number, brk.ah, &brk.session_id, error)) {
        return false;
    }
    brk.id = str_format(&server->arena, "%d", server->next_breakpoint++);
    *(ServerDosIntBreak *)vec_push(&server->dos_int_breaks) = brk;
    *result = empty_object(arena);
    protocol_set_string(*result, arena, "id", brk.id);
    protocol_set_integer(*result, arena, "int", brk.number);
    if (brk.ah < 0) {
        protocol_set_null(*result, arena, "ah");
    } else {
        protocol_set_integer(*result, arena, "ah", brk.ah);
    }
    if (brk.session_id != 0) {
        protocol_set_string(*result, arena, "session", str_format(arena, "%d", brk.session_id));
    } else {
        protocol_set_null(*result, arena, "session");
    }
    return true;
}

bool debugging_int_break_delete(Server *server, Arena *arena, const Value *args,
                                Value **result, Error *error) {
    Str id;
    if (!protocol_string(args, "id", &id, error)) {
        return false;
    }
    ServerDosIntBreak *items = server->dos_int_breaks.items;
    for (size_t i = 0; i < server->dos_int_breaks.count; i++) {
        if (!str_equal(items[i].id, id)) {
            continue;
        }
        if (items[i].session_id != 0 && server->has_dos) {
            dos_session_int_break_delete(&server->dos, items[i].session_id);
        }
        memmove(items + i, items + i + 1, (server->dos_int_breaks.count - i - 1) * sizeof *items);
        server->dos_int_breaks.count -= 1;
        break;
    }
    *result = empty_object(arena);
    protocol_set_string(*result, arena, "deleted", id);
    return true;
}

/* ------------------------------------------------------------------ run without debugging */

typedef struct {
    Arena arena;                /* this structure lives in it */
    Server *server;
    Process process;
    uint32_t pid;
    bool is_hosted;             /* through asmdbg-console-host, which prints "exit N" */
    Thread thread;
} ProgramWatch;

/* Waits for the program's end and sends program_exited. The watch is never freed: its
   thread must stay where it is, and it is a few bytes per run. */
static void watch_program(void *argument) {
    ProgramWatch *watch = argument;
    Arena *arena = &watch->arena;
    StrBuilder output;
    str_builder_init(&output, arena);
    bool has_code = false;
    int64_t code = 0;
    char buffer[4096];
    size_t bytes_read;
    Error error;
    while (!has_code && process_read(&watch->process, buffer, sizeof buffer, &bytes_read, &error)
           && bytes_read > 0) {
        if (!watch->is_hosted) {
            continue;           /* the program's own output: it has no console to show it */
        }
        str_builder_append(&output, (Str){ buffer, bytes_read });
        Str text = str_builder_result(&output);
        size_t at;
        if (str_find(text, STR_LIT("exit "), &at)) {
            size_t end = at + 5;
            while (end < text.length && text.data[end] != '\n' && text.data[end] != '\r') {
                end += 1;
            }
            if (end < text.length) {
                code = strtoll(str_to_cstr(arena, str_slice(text, at + 5, end)), nullptr, 10);
                has_code = true;
            }
        }
    }
    if (!has_code) {
        int exit_code = 0;
        (void)process_wait(&watch->process, &exit_code, &error);
        code = exit_code;
    }
    Value *event = value_new_object(arena);
    protocol_set_string(event, arena, "event", STR_LIT("program_exited"));
    protocol_set_integer(event, arena, "pid", watch->pid);
    protocol_set_integer(event, arena, "code", code);
    protocol_set_string(event, arena, "hex", str_format(arena, "0x%08X", (uint32_t)code));
    server_send(watch->server, event);
}

/* The first line of the console host: "pid N", or "error MESSAGE". */
static bool read_host_pid(ProgramWatch *watch, Error *error) {
    StrBuilder line;
    str_builder_init(&line, &watch->arena);
    char c;
    size_t bytes_read;
    while (process_read(&watch->process, &c, 1, &bytes_read, error) && bytes_read == 1 && c != '\n') {
        str_builder_append_char(&line, c);
    }
    Str first = str_trim(str_builder_result(&line));
    if (!str_starts_with(first, STR_LIT("pid "))) {
        size_t space;
        Str rest = str_find(first, STR_LIT(" "), &space) ? str_slice(first, space + 1, first.length) : (Str){ 0 };
        error_set(error, "nao consegui iniciar o programa: %.*s", STR_PRINT(rest));
        return false;
    }
    watch->pid = (uint32_t)strtoul(str_to_cstr(&watch->arena, str_slice(first, 4, first.length)), nullptr, 10);
    return true;
}

bool debugging_run_without_debugger(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                                    Value **result, Error *error) {
    if (is_dos_project(server)) {
        return dos_debugging_run_without_debugger(server, arena, result, error);
    }
    mutex_lock(&server->state_lock);
    Str program = server->program;
    Vec run_arguments = workspace_run_arguments(server);
    Str folder = workspace_run_folder(server);
    mutex_unlock(&server->state_lock);
    if (program.length == 0) {
        error_set(error, "escolha o executavel (Abrir executavel)");
        return false;
    }
    Str cwd = folder.length > 0 ? folder : file_folder_of(program);
    (void)workspace_toolchain_nasm(server, arena);       /* the toolchain's DLLs on PATH */
    Arena watch_arena;
    arena_init(&watch_arena, 16 * 1024);
    ProgramWatch *watch = arena_alloc(&watch_arena, sizeof *watch);
    watch->arena = watch_arena;
    watch->server = server;
    Vec arguments;
    vec_init(&arguments, arena, sizeof(Str));
    watch->is_hosted = new_console(arena);
    Str host = file_join(arena, server->own_folder, STR_LIT("asmdbg-console-host.exe"));
    if (watch->is_hosted) {
        /* The console host owns the console: it runs the program there and, when it exits,
           shows the exit code and waits for a key (a short program's window only flashed). */
        *(Str *)vec_push(&arguments) = STR_LIT("run");
        *(Str *)vec_push(&arguments) = program;
    }
    for (size_t i = 0; i < run_arguments.count; i++) {
        *(Str *)vec_push(&arguments) = *(Str *)vec_at(&run_arguments, i);
    }
    ProcessCommand command = {
        .program = watch->is_hosted ? host : program,
        .arguments = arguments.items,
        .argument_count = arguments.count,
        .working_directory = cwd,
        .new_console = watch->is_hosted,
    };
    if (!process_start(&command, &watch->process, error)) {
        return false;
    }
    if (watch->is_hosted) {
        if (!read_host_pid(watch, error)) {
            int ignored;
            Error wait_error;
            (void)process_wait(&watch->process, &ignored, &wait_error);
            process_close(&watch->process);
            return false;
        }
    } else {
        watch->pid = process_id(&watch->process);
    }
    Value *event = value_new_object(arena);
    protocol_set_string(event, arena, "event", STR_LIT("program_started"));
    protocol_set_integer(event, arena, "pid", watch->pid);
    protocol_set_string(event, arena, "program", program);
    server_send(server, event);
    thread_start(&watch->thread, watch_program, watch);
    *result = empty_object(arena);
    protocol_set_integer(*result, arena, "pid", watch->pid);
    protocol_set_string(*result, arena, "cwd", cwd);
    protocol_set(*result, "args", protocol_string_array(arena, &run_arguments));
    return true;
}
