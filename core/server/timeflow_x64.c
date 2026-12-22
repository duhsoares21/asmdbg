/*
 * server/timeflow_x64.c — the TimeFlow commands for x86-64 programs (phase FX3a). See
 * timeflow.h.
 *
 * The program is the one `asmdbg timeflow build` made: it records by itself into a shared
 * memory named after its process (timeflow/x64_layout.h), with no debugger. flow_x64_pause
 * asks it to wait at the next pass through the frame marker and, once it waits, reads what
 * it recorded into a TfRecording (timeflow/x64_ring); from then on every flow_* question
 * answers from that recording, which stays as it was until the next pause, also after the
 * program goes on, ends or is stopped.
 */
#include "server/timeflow.h"

#include <string.h>

#include "base/clock.h"
#include "base/file.h"
#include "server/protocol.h"

constexpr int64_t DEFAULT_RING_MB = 256;
constexpr int64_t MAX_RING_MB = 4096;
constexpr double START_TIMEOUT = 10.0;
constexpr int64_t DEFAULT_PAUSE_MS = 5000;

static void forget_recording(Server *server) {
    if (server->has_flow_x64_recording) {
        tf_recording_free(&server->flow_x64_recording);
        server->has_flow_x64_recording = false;
    }
    tf_index_free(&server->flow_index);
    tf_compare_free(&server->flow_compare);
}

void timeflow_x64_close(Server *server) {
    forget_recording(server);
    if (!server->has_flow_x64) {
        return;
    }
    int exit_code;
    if (!process_has_exited(&server->flow_x64_process, &exit_code)) {
        server->flow_x64_ring.header->pause_request = 0;
        process_kill(&server->flow_x64_process);
    }
    process_close(&server->flow_x64_process);
    tfx_ring_close(&server->flow_x64_ring);
    arena_free(&server->flow_x64_arena);
    server->has_flow_x64 = false;
}

static bool require_program(Server *server, Error *error) {
    if (!server->has_flow_x64) {
        error_set(error, "nenhum programa x86-64 gravando: use flow_x64_start");
        return false;
    }
    return true;
}

static bool has_frame_marker(const TfxMap *map) {
    for (size_t i = 0; i < map->instructions.count; i++) {
        const TfxInstruction *instruction = vec_at(&map->instructions, i);
        if ((instruction->flags & TFX_INSTRUCTION_FRAME) != 0) {
            return true;
        }
    }
    return false;
}

bool timeflow_x64_start(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error) {
    Str program;
    if (!protocol_string(args, "program", &program, error)) {
        return false;
    }
    bool has_size;
    int64_t megabytes = DEFAULT_RING_MB;
    if (!protocol_optional_integer(args, "ring_mb", &has_size, &megabytes, error)) {
        return false;
    }
    if (megabytes < 1 || megabytes > MAX_RING_MB) {
        error_set(error, "tamanho do anel invalido: de 1 a %lld MB", (long long)MAX_RING_MB);
        return false;
    }
    timeflow_x64_close(server);
    timeflow_close_file(server);
    arena_init(&server->flow_x64_arena, 256 * 1024);
    Arena *own = &server->flow_x64_arena;
    program = file_full_path(own, program);
    if (!file_exists(program)) {
        arena_free(own);
        error_set(error, "programa nao encontrado: %.*s", STR_PRINT(program));
        return false;
    }
    if (!tfx_map_load(own, program, &server->flow_x64_map, error)) {
        arena_free(own);
        return false;
    }

    process_set_environment_variable(STR_LIT("ASMDBG_TF_RING_MB"),
                                     str_format(arena, "%lld", (long long)megabytes));
    process_set_environment_variable(STR_LIT("ASMDBG_TF_NAME"), STR_LIT(""));
    Vec arguments = protocol_string_list(arena, args, "args");
    ProcessCommand command = {
        .program = program,
        .arguments = arguments.items,
        .argument_count = arguments.count,
        .working_directory = file_folder_of(program),
    };
    if (!process_start_unattached(&command, &server->flow_x64_process, error)) {
        arena_free(own);
        return false;
    }
    Str name = tfx_ring_name(own, process_id(&server->flow_x64_process));
    double deadline = clock_seconds() + START_TIMEOUT;
    for (;;) {
        Error not_yet;
        if (tfx_ring_open(name, &server->flow_x64_ring, &not_yet)) {
            break;
        }
        int exit_code;
        bool has_ended = process_has_exited(&server->flow_x64_process, &exit_code);
        if (has_ended || clock_seconds() > deadline) {
            if (!has_ended) {
                process_kill(&server->flow_x64_process);
            }
            process_close(&server->flow_x64_process);
            arena_free(own);
            if (has_ended) {
                error_set(error, "o programa terminou antes de gravar (codigo %d): %s",
                          exit_code, not_yet.message);
            } else {
                error_set(error, "a gravacao nao comecou: %s", not_yet.message);
            }
            return false;
        }
        clock_sleep(0.005);
    }
    server->has_flow_x64 = true;
    const TfxHeader *header = server->flow_x64_ring.header;
    server->flow_x64_ring_bytes = header->chunk_size * header->chunk_count;
    tf_info_init(&server->flow_x64_info, own);
    server->flow_x64_info.ring = server->flow_x64_ring_bytes;
    tfx_build_info(&server->flow_x64_map, header->image_base, &server->flow_x64_info);

    const TfxMap *map = &server->flow_x64_map;
    *result = value_new_object(arena);
    protocol_set_unsigned(*result, arena, "pid", process_id(&server->flow_x64_process));
    protocol_set_unsigned(*result, arena, "ring", server->flow_x64_ring_bytes);
    protocol_set_unsigned(*result, arena, "chunks", header->chunk_count);
    protocol_set_unsigned(*result, arena, "chunk_size", header->chunk_size);
    protocol_set_unsigned(*result, arena, "instructions", map->instructions.count);
    protocol_set_unsigned(*result, arena, "blocks", map->blocks.count);
    protocol_set_unsigned(*result, arena, "unseen", map->unseen);
    protocol_set_bool(*result, arena, "has_frame", has_frame_marker(map));
    protocol_set_string(*result, arena, "program", program);
    return true;
}

static Value *program_status(Server *server, Arena *arena) {
    Value *status = value_new_object(arena);
    const TfxHeader *header = server->flow_x64_ring.header;
    int exit_code = 0;
    bool has_ended = process_has_exited(&server->flow_x64_process, &exit_code);
    protocol_set_bool(status, arena, "running", !has_ended);
    protocol_set_bool(status, arena, "paused", !has_ended && header->paused != 0);
    protocol_set_bool(status, arena, "exited", header->exited != 0);
    if (has_ended) {
        protocol_set_integer(status, arena, "exit_code", exit_code);
    }
    protocol_set_unsigned(status, arena, "frames", header->frames);
    protocol_set_unsigned(status, arena, "chunks_started", header->sequence);
    protocol_set_unsigned(status, arena, "base_tick", header->base_tick);
    protocol_set_unsigned(status, arena, "lost", header->lost);
    protocol_set_unsigned(status, arena, "image_base", header->image_base);
    protocol_set_unsigned(status, arena, "memory_start", header->base_address);
    protocol_set_unsigned(status, arena, "memory_size", header->base_size);
    return status;
}

bool timeflow_x64_status(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                         Value **result, Error *error) {
    if (!require_program(server, error)) {
        return false;
    }
    *result = program_status(server, arena);
    return true;
}

/* Reads the ring into the server's recording (the program waits or has ended). */
static bool read_recording(Server *server, Error *error) {
    forget_recording(server);
    const TfxHeader *header = server->flow_x64_ring.header;
    uint64_t kept = header->sequence < header->chunk_count ? header->sequence
                                                           : header->chunk_count;
    uint64_t used = kept * header->chunk_size;
    uint64_t journal = used * 12;
    journal = journal < (1u << 20) ? (1u << 20) : journal > (1ull << 30) ? (1ull << 30) : journal;
    if (!tfx_ring_read(&server->flow_x64_ring, &server->flow_x64_map, (size_t)journal,
                       &server->flow_x64_recording, &server->flow_x64_stats, error)) {
        return false;
    }
    server->has_flow_x64_recording = true;
    return true;
}

static Value *read_value(Server *server, Arena *arena) {
    const TfxReadStats *stats = &server->flow_x64_stats;
    Value *read = value_new_object(arena);
    protocol_set_unsigned(read, arena, "blocks", stats->blocks);
    protocol_set_unsigned(read, arena, "writes", stats->writes);
    protocol_set_unsigned(read, arena, "unknown_blocks", stats->unknown_blocks);
    protocol_set_unsigned(read, arena, "orphan_writes", stats->orphan_writes);
    protocol_set_unsigned(read, arena, "gaps", stats->gaps);
    return read;
}

/* Waits until the program waits at the frame marker or has ended; false on timeout. */
static bool wait_for_pause(Server *server, int64_t timeout_ms) {
    TfxHeader *header = server->flow_x64_ring.header;
    header->pause_request = 1;
    double deadline = clock_seconds() + (double)timeout_ms / 1000.0;
    for (;;) {
        int exit_code;
        if (header->paused != 0 || process_has_exited(&server->flow_x64_process, &exit_code)) {
            return true;
        }
        if (clock_seconds() > deadline) {
            header->pause_request = 0;
            return false;
        }
        clock_sleep(0.001);
    }
}

bool timeflow_x64_pause(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error) {
    if (!require_program(server, error)) {
        return false;
    }
    bool has_timeout;
    int64_t timeout_ms = DEFAULT_PAUSE_MS;
    if (!protocol_optional_integer(args, "timeout_ms", &has_timeout, &timeout_ms, error)) {
        return false;
    }
    if (!wait_for_pause(server, timeout_ms)) {
        error_set(error, "o programa nao passou pelo marcador de frame em %lld ms",
                  (long long)timeout_ms);
        return false;
    }
    if (!read_recording(server, error)) {
        return false;
    }
    TimeflowView view;
    if (!timeflow_view(server, &view, error)) {
        return false;
    }
    *result = timeflow_status_of(arena, &view);
    Value *program = program_status(server, arena);
    protocol_set(*result, "program", program);
    protocol_set(*result, "read", read_value(server, arena));
    return true;
}

bool timeflow_x64_resume(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                         Value **result, Error *error) {
    if (!require_program(server, error)) {
        return false;
    }
    server->flow_x64_ring.header->pause_request = 0;
    *result = value_new_object(arena);
    protocol_set_bool(*result, arena, "resumed", true);
    return true;
}

bool timeflow_x64_stop(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                       Value **result, Error *error) {
    if (!require_program(server, error)) {
        return false;
    }
    /* Read at the frame marker if it gets there soon, so the recording ends exactly. */
    if (wait_for_pause(server, 1000) && !read_recording(server, error)) {
        return false;
    }
    int exit_code;
    if (!process_has_exited(&server->flow_x64_process, &exit_code)) {
        process_kill(&server->flow_x64_process);
        Error ignored;
        (void)process_wait(&server->flow_x64_process, &exit_code, &ignored);
    }
    *result = program_status(server, arena);
    if (server->has_flow_x64_recording) {
        protocol_set(*result, "read", read_value(server, arena));
    }
    return true;
}
