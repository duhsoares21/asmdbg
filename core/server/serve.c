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
#include "server/protocol.h"
#include "server/server.h"
#include "server/timeflow.h"
#include "server/variables.h"
#include "server/workspace.h"

typedef struct {
    const char *name;
    ServerCommand run;
    bool is_at_once;
} CommandEntry;

static const CommandEntry COMMANDS[] = {
    { "open", workspace_open, false },
    { "reload", workspace_reload, false },
    { "set_program", workspace_set_program, false },
    { "check", workspace_check, false },
    { "suppress", workspace_suppress, false },
    { "source", workspace_source, false },
    { "definition", workspace_definition, false },
    { "references", workspace_references, false },
    { "build_type", workspace_build_type, false },
    { "new_project", workspace_new_project, false },
    { "completions", workspace_completions, true },
    { "signature", workspace_signature, true },
    { "run_settings", workspace_run_settings, true },
    { "tools_status", workspace_tools_status, true },
    { "docs_status", documentation_status, true },
    { "docs_search", documentation_search, true },
    { "docs_page", documentation_page, true },
    { "docs_lookup", documentation_lookup, true },

    { "break_set", debugging_break_set, false },
    { "break_del", debugging_break_delete, false },
    { "break_list", debugging_break_list, false },
    { "run", debugging_run, false },
    { "start", debugging_start, false },
    { "cont", debugging_continue, false },
    { "step", debugging_step, false },
    { "next", debugging_next, false },
    { "stepi", debugging_step_instruction, false },
    { "nexti", debugging_next_instruction, false },
    { "finish", debugging_finish, false },
    { "back", debugging_back, false },
    { "kill", debugging_kill, false },
    { "align_check", debugging_align_check, false },
    { "attach", debugging_attach, false },
    { "state", debugging_state, false },
    { "explain", debugging_explain, false },
    { "memory", debugging_memory, false },
    { "symbol", debugging_symbol, false },
    { "evaluate", debugging_evaluate, false },
    { "variables", variables_of_frame, false },
    { "variable", variables_view, false },
    { "console", debugging_console, false },
    { "libraries", debugging_libraries, false },
    { "watch", debugging_watch, false },
    { "watch_del", debugging_watch_delete, false },
    { "int_break", debugging_int_break, false },
    { "int_break_del", debugging_int_break_delete, false },
    { "interrupt", debugging_interrupt, true },
    { "run_nodebug", debugging_run_without_debugger, true },

    { "history", dos_debugging_history, false },
    { "dos_debug_list", dos_debugging_debug_list, false },
    { "dos_key", dos_debugging_key, true },
    { "dos_keyevent", dos_debugging_key_event, true },
    { "dos_speed", dos_debugging_speed, true },
    { "dos_font", dos_debugging_font, true },
    { "dos_screen", dos_debugging_screen, true },
    { "flow_start", timeflow_start, false },
    { "flow_stop", timeflow_stop, false },
    { "flow_status", timeflow_status, false },
    { "flow_runs", timeflow_runs, false },
    { "flow_hits", timeflow_hits, false },
    { "flow_frames", timeflow_frames, false },
    { "flow_set_frame", timeflow_set_frame, false },
    { "flow_value", timeflow_value, false },
    { "flow_last_write", timeflow_last_write, false },
    { "flow_writes", timeflow_writes, false },
    { "flow_save", timeflow_save, false },
    { "flow_open", timeflow_open, false },
    { "flow_close", timeflow_close, false },
    { "flow_screen", timeflow_screen, false },
    { "flow_sources", timeflow_sources, false },
    { "flow_source", timeflow_source, false },
    { "flow_symbols", timeflow_symbols, false },
    { "flow_facts", timeflow_facts, false },
    { "flow_at", timeflow_at, false },
    { "flow_loops", timeflow_loops, false },
    { "flow_changes", timeflow_changes, false },
    { "flow_segments", timeflow_segments, false },
    { "flow_compare", timeflow_compare, false },
    { "flow_compare_at", timeflow_compare_at, false },
    { "flow_mark", timeflow_mark, false },
    { "flow_unmark", timeflow_unmark, false },
    { "flow_marks", timeflow_marks, false },
    { "flow_view", timeflow_view_state, false },
    { "flow_x64_start", timeflow_x64_start, false },
    { "flow_x64_status", timeflow_x64_status, false },
    { "flow_x64_pause", timeflow_x64_pause, false },
    { "flow_x64_resume", timeflow_x64_resume, false },
    { "flow_x64_stop", timeflow_x64_stop, false },
    { "flow_x64_live", timeflow_x64_live, false },
    { "flow_x64_mark", timeflow_x64_mark, false },
    { "flow_x64_suggest", timeflow_x64_suggest, false },
    { "flow_x64_rates", timeflow_x64_rates, false },
    { "flow_suggest_align", timeflow_suggest_align, false },
    { "flow_outside", timeflow_outside, false },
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
    bool is_ok = entry->run(server, arena, args, &result, &error);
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
