/*
 * server/server.c — the server's state and the way messages go out. See server.h.
 */
#include "server/server.h"

#include <string.h>

#include "base/json.h"
#include "server/timeflow.h"

void server_init(Server *server, FILE *output) {
    /* Not a compound literal: the server holds whole emulated machines (megabytes), which
       would be built on the stack first. */
    memset(server, 0, sizeof *server);
    server->output = output;
    server->next_breakpoint = 1;
    arena_init(&server->arena, 256 * 1024);
    mutex_init(&server->write_lock);
    mutex_init(&server->state_lock);
    mutex_init(&server->session_lock);
    mutex_init(&server->docs_lock);
    mutex_init(&server->queue_lock);
    condition_init(&server->queue_changed);
    server->own_folder = process_own_folder(&server->arena);
    vec_init(&server->retired_projects, &server->arena, sizeof(Arena));
    vec_init(&server->arguments, &server->arena, sizeof(Str));
    vec_init(&server->breakpoints, &server->arena, sizeof(ServerBreakpoint));
    vec_init(&server->dos_watches, &server->arena, sizeof(ServerDosWatch));
    vec_init(&server->dos_int_breaks, &server->arena, sizeof(ServerDosIntBreak));
    arena_init(&server->registers_arena, 16 * 1024);
    vec_init(&server->previous_registers, &server->registers_arena, sizeof(GdbRegister));
    c_compiler_cache_init(&server->c_compiler_cache);
}

void server_send(Server *server, const Value *message) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    StrBuilder line;
    str_builder_init(&line, &arena);
    json_write(&line, message, 0);
    str_builder_append_char(&line, '\n');
    Str text = str_builder_result(&line);
    mutex_lock(&server->write_lock);
    fwrite(text.data, 1, text.length, server->output);
    fflush(server->output);
    mutex_unlock(&server->write_lock);
    arena_free(&arena);
}

void server_log(Server *server, Str text) {
    Arena arena;
    arena_init(&arena, 4096);
    Value *event = value_new_object(&arena);
    value_object_set(event, STR_LIT("event"), value_new_string(&arena, STR_LIT("log")));
    value_object_set(event, STR_LIT("text"), value_new_string(&arena, text));
    server_send(server, event);
    arena_free(&arena);
}

const Project *server_project(const Server *server) {
    return server->has_project ? &server->project : nullptr;
}

static void close_nodebug_dos(Server *server) {
    if (!server->has_nodebug_dos) {
        return;
    }
    dos_session_close(&server->nodebug_dos);
    thread_join(&server->nodebug_dos_thread);
    dos_session_free(&server->nodebug_dos);
    server->has_nodebug_dos = false;
}

void server_close_session(Server *server) {
    mutex_lock(&server->session_lock);
    close_nodebug_dos(server);
    if (server->has_gdb) {
        gdb_session_close(&server->gdb);
        server->has_gdb = false;
    }
    if (server->has_dos) {
        dos_session_close(&server->dos);
        dos_session_free(&server->dos);
        server->has_dos = false;
    }
    if (server->has_dos_program) {
        arena_free(&server->dos_program_arena);
        server->has_dos_program = false;
    }
    mutex_unlock(&server->session_lock);
    arena_free(&server->registers_arena);
    arena_init(&server->registers_arena, 16 * 1024);
    vec_init(&server->previous_registers, &server->registers_arena, sizeof(GdbRegister));
    for (size_t i = 0; i < server->retired_projects.count; i++) {
        arena_free(vec_at(&server->retired_projects, i));
    }
    server->retired_projects.count = 0;
    server->is_session_stale = false;
}

void server_free(Server *server) {
    server_close_session(server);
    if (server->has_nodebug_host) {
        process_close(&server->nodebug_host);
    }
    if (server->has_project) {
        arena_free(&server->project_arena);
    }
    if (server->has_navigation) {
        arena_free(&server->navigation_arena);
    }
    if (server->has_catalog) {
        arena_free(&server->catalog_arena);
    }
    if (server->has_docs) {
        arena_free(&server->docs_arena);
    }
    if (server->has_flow_info) {
        arena_free(&server->flow_info_arena);
    }
    if (server->has_flow_file) {
        tf_recording_free(&server->flow_file_recording);
        tf_screens_free(&server->flow_file_screens);
        arena_free(&server->flow_file_arena);
    }
    timeflow_x64_close(server);
    arena_free(&server->flow_frame_arena);
    arena_free(&server->flow_capture_arena);
    tf_index_free(&server->flow_index);
    tf_compare_free(&server->flow_compare);
    arena_free(&server->registers_arena);
    c_compiler_cache_free(&server->c_compiler_cache);
    arena_free(&server->arena);
}
