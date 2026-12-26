/*
 * server/serve.c — reading requests, the worker that runs them, and the table of commands.
 *
 * The reading thread parses each line. Commands marked "at once" are answered right there,
 * even while the worker waits for the program; the others join the worker's queue and are
 * answered in order. "quit" and the end of the input wait for the queue to empty first (a
 * barrier job), so nothing asked is left unanswered.
 */
#include "server/serve.h"

#include <stdio.h>

#include "base/json.h"
#include "server/debugging.h"
#include "server/documentation.h"
#include "server/dos_debugging.h"
#include "server/licensing.h"
#include "server/protocol.h"
#include "server/server.h"
#include "server/timeflow.h"
#include "server/variables.h"
#include "server/workspace.h"

/* What the license blocks: compiling, debugging, analysing and recording. A session already
   open is let through to its end, so the program being debugged is never abandoned halfway. */
typedef enum : uint8_t {
    COMMAND_IS_FREE,
    COMMAND_NEEDS_LICENSE,
    COMMAND_LICENSE_TO_START,   /* it opens a debugging session when there is none */
} CommandLicense;

typedef struct {
    const char *name;
    ServerCommand run;
    bool is_at_once;
    CommandLicense license;
} CommandEntry;

static const CommandEntry COMMANDS[] = {
    { "open", workspace_open, false, COMMAND_IS_FREE },
    { "reload", workspace_reload, false, COMMAND_IS_FREE },
    { "set_program", workspace_set_program, false, COMMAND_IS_FREE },
    { "check", workspace_check, false, COMMAND_NEEDS_LICENSE },
    { "suppress", workspace_suppress, false, COMMAND_NEEDS_LICENSE },
    { "source", workspace_source, false, COMMAND_IS_FREE },
    { "definition", workspace_definition, false, COMMAND_IS_FREE },
    { "references", workspace_references, false, COMMAND_IS_FREE },
    { "build_type", workspace_build_type, false, COMMAND_IS_FREE },
    { "new_project", workspace_new_project, false, COMMAND_NEEDS_LICENSE },
    { "completions", workspace_completions, true, COMMAND_IS_FREE },
    { "signature", workspace_signature, true, COMMAND_IS_FREE },
    { "run_settings", workspace_run_settings, true, COMMAND_IS_FREE },
    { "tools_status", workspace_tools_status, true, COMMAND_IS_FREE },
    { "license_status", licensing_status, true, COMMAND_IS_FREE },
    { "docs_status", documentation_status, true, COMMAND_IS_FREE },
    { "docs_search", documentation_search, true, COMMAND_IS_FREE },
    { "docs_page", documentation_page, true, COMMAND_IS_FREE },
    { "docs_lookup", documentation_lookup, true, COMMAND_IS_FREE },

    { "break_set", debugging_break_set, false, COMMAND_IS_FREE },
    { "break_del", debugging_break_delete, false, COMMAND_IS_FREE },
    { "break_list", debugging_break_list, false, COMMAND_IS_FREE },
    { "run", debugging_run, false, COMMAND_NEEDS_LICENSE },
    { "start", debugging_start, false, COMMAND_NEEDS_LICENSE },
    { "cont", debugging_continue, false, COMMAND_LICENSE_TO_START },
    { "step", debugging_step, false, COMMAND_LICENSE_TO_START },
    { "next", debugging_next, false, COMMAND_LICENSE_TO_START },
    { "stepi", debugging_step_instruction, false, COMMAND_LICENSE_TO_START },
    { "nexti", debugging_next_instruction, false, COMMAND_LICENSE_TO_START },
    { "finish", debugging_finish, false, COMMAND_LICENSE_TO_START },
    { "back", debugging_back, false, COMMAND_IS_FREE },
    { "kill", debugging_kill, false, COMMAND_IS_FREE },
    { "align_check", debugging_align_check, false, COMMAND_NEEDS_LICENSE },
    { "attach", debugging_attach, false, COMMAND_NEEDS_LICENSE },
    { "state", debugging_state, false, COMMAND_IS_FREE },
    { "explain", debugging_explain, false, COMMAND_IS_FREE },
    { "memory", debugging_memory, false, COMMAND_LICENSE_TO_START },
    { "symbol", debugging_symbol, false, COMMAND_LICENSE_TO_START },
    { "evaluate", debugging_evaluate, false, COMMAND_LICENSE_TO_START },
    { "variables", variables_of_frame, false, COMMAND_IS_FREE },
    { "variable", variables_view, false, COMMAND_IS_FREE },
    { "console", debugging_console, false, COMMAND_LICENSE_TO_START },
    { "libraries", debugging_libraries, false, COMMAND_IS_FREE },
    { "watch", debugging_watch, false, COMMAND_LICENSE_TO_START },
    { "watch_del", debugging_watch_delete, false, COMMAND_IS_FREE },
    { "int_break", debugging_int_break, false, COMMAND_IS_FREE },
    { "int_break_del", debugging_int_break_delete, false, COMMAND_IS_FREE },
    { "interrupt", debugging_interrupt, true, COMMAND_IS_FREE },
    { "run_nodebug", debugging_run_without_debugger, true, COMMAND_NEEDS_LICENSE },

    { "history", dos_debugging_history, false, COMMAND_IS_FREE },
    { "dos_debug_list", dos_debugging_debug_list, false, COMMAND_IS_FREE },
    { "dos_key", dos_debugging_key, true, COMMAND_IS_FREE },
    { "dos_keyevent", dos_debugging_key_event, true, COMMAND_IS_FREE },
    { "dos_speed", dos_debugging_speed, true, COMMAND_IS_FREE },
    { "dos_font", dos_debugging_font, true, COMMAND_IS_FREE },
    { "dos_screen", dos_debugging_screen, true, COMMAND_IS_FREE },
    { "flow_start", timeflow_start, false, COMMAND_NEEDS_LICENSE },
    { "flow_stop", timeflow_stop, false, COMMAND_IS_FREE },
    { "flow_status", timeflow_status, false, COMMAND_IS_FREE },
    { "flow_runs", timeflow_runs, false, COMMAND_IS_FREE },
    { "flow_hits", timeflow_hits, false, COMMAND_IS_FREE },
    { "flow_frames", timeflow_frames, false, COMMAND_IS_FREE },
    { "flow_set_frame", timeflow_set_frame, false, COMMAND_IS_FREE },
    { "flow_value", timeflow_value, false, COMMAND_IS_FREE },
    { "flow_last_write", timeflow_last_write, false, COMMAND_IS_FREE },
    { "flow_writes", timeflow_writes, false, COMMAND_IS_FREE },
    { "flow_save", timeflow_save, false, COMMAND_IS_FREE },
    { "flow_open", timeflow_open, false, COMMAND_NEEDS_LICENSE },
    { "flow_close", timeflow_close, false, COMMAND_IS_FREE },
    { "flow_screen", timeflow_screen, false, COMMAND_IS_FREE },
    { "flow_sources", timeflow_sources, false, COMMAND_IS_FREE },
    { "flow_source", timeflow_source, false, COMMAND_IS_FREE },
    { "flow_symbols", timeflow_symbols, false, COMMAND_IS_FREE },
    { "flow_facts", timeflow_facts, false, COMMAND_IS_FREE },
    { "flow_at", timeflow_at, false, COMMAND_IS_FREE },
    { "flow_loops", timeflow_loops, false, COMMAND_IS_FREE },
    { "flow_changes", timeflow_changes, false, COMMAND_IS_FREE },
    { "flow_segments", timeflow_segments, false, COMMAND_IS_FREE },
    { "flow_compare", timeflow_compare, false, COMMAND_IS_FREE },
    { "flow_compare_at", timeflow_compare_at, false, COMMAND_IS_FREE },
    { "flow_mark", timeflow_mark, false, COMMAND_IS_FREE },
    { "flow_unmark", timeflow_unmark, false, COMMAND_IS_FREE },
    { "flow_marks", timeflow_marks, false, COMMAND_IS_FREE },
    { "flow_view", timeflow_view_state, false, COMMAND_IS_FREE },
    { "flow_x64_start", timeflow_x64_start, false, COMMAND_NEEDS_LICENSE },
    { "flow_x64_status", timeflow_x64_status, false, COMMAND_IS_FREE },
    { "flow_x64_pause", timeflow_x64_pause, false, COMMAND_IS_FREE },
    { "flow_x64_resume", timeflow_x64_resume, false, COMMAND_IS_FREE },
    { "flow_x64_stop", timeflow_x64_stop, false, COMMAND_IS_FREE },
    { "flow_x64_live", timeflow_x64_live, false, COMMAND_IS_FREE },
    { "flow_x64_mark", timeflow_x64_mark, false, COMMAND_IS_FREE },
    { "flow_x64_suggest", timeflow_x64_suggest, false, COMMAND_IS_FREE },
    { "flow_x64_rates", timeflow_x64_rates, false, COMMAND_IS_FREE },
    { "flow_suggest_align", timeflow_suggest_align, false, COMMAND_IS_FREE },
    { "flow_outside", timeflow_outside, false, COMMAND_IS_FREE },
};

static const CommandEntry *find_command(Str name) {
    for (size_t i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; i++) {
        if (str_equal(name, str_from_cstr(COMMANDS[i].name))) {
            return &COMMANDS[i];
        }
    }
    return nullptr;
}

static Str command_name(const Value *request) {
    const Value *name = value_object_get(request, STR_LIT("cmd"));
    return name != nullptr && name->kind == VALUE_STRING ? name->string : (Str){ 0 };
}

static Value *request_id(Arena *arena, const Value *request) {
    Value *id = value_object_get(request, STR_LIT("id"));
    return id != nullptr ? id : value_new_null(arena);
}

static void reply(Server *server, Arena *arena, const Value *request, bool is_ok, Value *result,
                  const Error *error) {
    Value *answer = value_new_object(arena);
    protocol_set(answer, "id", request_id(arena, request));
    protocol_set_bool(answer, arena, "ok", is_ok);
    if (is_ok) {
        protocol_set(answer, "result", result);
    } else {
        protocol_set_string(answer, arena, "error", str_from_cstr(error->message));
    }
    server_send(server, answer);
}

/* COMMAND_LICENSE_TO_START commands run on the worker, the only thread that opens sessions. */
static bool is_allowed(const Server *server, Arena *arena, const CommandEntry *entry,
                       Error *error) {
    if (entry->license == COMMAND_IS_FREE
        || (entry->license == COMMAND_LICENSE_TO_START && (server->has_gdb || server->has_dos))) {
        return true;
    }
    return licensing_allows(arena, error);
}

static void handle(Server *server, Arena *arena, const Value *request) {
    Str name = command_name(request);
    const CommandEntry *entry = find_command(name);
    Error error = { 0 };
    if (entry == nullptr) {
        error_set(&error, "comando desconhecido: %.*s", STR_PRINT(name));
        reply(server, arena, request, false, nullptr, &error);
        return;
    }
    const Value *args = value_object_get(request, STR_LIT("args"));
    Value *result = nullptr;
    bool is_ok = is_allowed(server, arena, entry, &error)
                 && entry->run(server, arena, args, &result, &error);
    if (is_ok && result == nullptr) {
        result = value_new_object(arena);
    }
    if (!is_ok && error.message[0] == '\0') {
        error_set(&error, "erro em %.*s", STR_PRINT(name));
    }
    reply(server, arena, request, is_ok, result, &error);
}

/* ------------------------------------------------------------------ the worker */

struct ServerJob {
    ServerJob *next;
    Arena arena;                /* the job lives in it */
    Value *request;             /* nullptr: a barrier */
    bool is_done;               /* barrier reached, under queue_lock */
};

static ServerJob *new_job(Value *request, Arena arena) {
    ServerJob *job = arena_alloc(&arena, sizeof *job);
    job->arena = arena;
    job->request = request;
    return job;
}

static void enqueue(Server *server, ServerJob *job) {
    mutex_lock(&server->queue_lock);
    if (server->queue_tail != nullptr) {
        server->queue_tail->next = job;
    } else {
        server->queue_head = job;
    }
    server->queue_tail = job;
    condition_wake_all(&server->queue_changed);
    mutex_unlock(&server->queue_lock);
}

static void work(void *argument) {
    Server *server = argument;
    for (;;) {
        mutex_lock(&server->queue_lock);
        while (server->queue_head == nullptr) {
            condition_wait(&server->queue_changed, &server->queue_lock, 3600.0);
        }
        ServerJob *job = server->queue_head;
        server->queue_head = job->next;
        if (server->queue_head == nullptr) {
            server->queue_tail = nullptr;
        }
        if (job->request == nullptr) {
            job->is_done = true;
            condition_wake_all(&server->queue_changed);
            mutex_unlock(&server->queue_lock);
            continue;           /* the reading thread frees the barrier */
        }
        mutex_unlock(&server->queue_lock);
        handle(server, &job->arena, job->request);
        Arena arena = job->arena;
        arena_free(&arena);
    }
}

/* Waits until the worker has served everything queued before this call. */
static void wait_for_queue(Server *server) {
    Arena arena;
    arena_init(&arena, 1024);
    ServerJob *barrier = new_job(nullptr, arena);
    enqueue(server, barrier);
    mutex_lock(&server->queue_lock);
    while (!barrier->is_done) {
        condition_wait(&server->queue_changed, &server->queue_lock, 3600.0);
    }
    mutex_unlock(&server->queue_lock);
    Arena used = barrier->arena;
    arena_free(&used);
}

/* ------------------------------------------------------------------ reading */

/* One line of standard input, without its end; false at the end of the input. */
static bool read_line(Arena *arena, Str *line) {
    StrBuilder text;
    str_builder_init(&text, arena);
    char buffer[65536];
    bool has_read = false;
    while (fgets(buffer, sizeof buffer, stdin) != nullptr) {
        has_read = true;
        Str piece = str_from_cstr(buffer);
        str_builder_append(&text, piece);
        if (piece.length > 0 && piece.data[piece.length - 1] == '\n') {
            break;
        }
    }
    *line = str_trim(str_builder_result(&text));
    return has_read;
}

int serve_run(void) {
    static Server server;
    server_init(&server, stdout);
    thread_start(&server.worker, work, &server);
    Arena hello_arena;
    arena_init(&hello_arena, 1024);
    Value *hello = value_new_object(&hello_arena);
    protocol_set_string(hello, &hello_arena, "event", STR_LIT("hello"));
    protocol_set_string(hello, &hello_arena, "version", STR_LIT(ASMDBG_VERSION));
    server_send(&server, hello);
    arena_free(&hello_arena);
    licensing_start(&server);

    for (;;) {
        Arena arena;
        arena_init(&arena, 64 * 1024);
        Str line;
        if (!read_line(&arena, &line)) {
            arena_free(&arena);
            break;
        }
        Value *request;
        Error error;
        if (line.length == 0) {
            arena_free(&arena);
            continue;
        }
        if (!json_parse(&arena, line, &request, &error) || request->kind != VALUE_OBJECT) {
            server_log(&server, str_format(&arena, "JSON invalido: %s",
                                           request != nullptr && request->kind != VALUE_OBJECT
                                               ? "esperado um objeto" : error.message));
            arena_free(&arena);
            continue;
        }
        Str name = command_name(request);
        if (str_equal(name, STR_LIT("quit"))) {
            wait_for_queue(&server);
            Value *bye = value_new_object(&arena);
            protocol_set_bool(bye, &arena, "bye", true);
            reply(&server, &arena, request, true, bye, nullptr);
            arena_free(&arena);
            break;
        }
        const CommandEntry *entry = find_command(name);
        if (entry != nullptr && entry->is_at_once) {
            handle(&server, &arena, request);
            arena_free(&arena);
            continue;
        }
        if (str_equal(name, STR_LIT("kill"))) {
            debugging_urgent_kill(&server);
        }
        enqueue(&server, new_job(request, arena));
    }
    wait_for_queue(&server);
    server_free(&server);
    return 0;
}
