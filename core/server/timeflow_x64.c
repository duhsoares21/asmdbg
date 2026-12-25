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

#include "analysis/frame_marker.h"
#include "analysis/program.h"
#include "base/clock.h"
#include "base/file.h"
#include "base/remote_thread.h"
#include "nasm/symbols.h"
#include "server/protocol.h"
#include "server/workspace.h"

constexpr int64_t DEFAULT_RING_MB = 256;
constexpr int64_t MAX_RING_MB = 4096;
constexpr double START_TIMEOUT = 10.0;
constexpr int64_t DEFAULT_PAUSE_MS = 5000;
constexpr int64_t MIN_RING_PART_MB = 8;
constexpr double STOP_WAIT_MS = 1000;
constexpr int STOP_ATTEMPTS = 200;
constexpr double RESUME_WAIT_S = 2.0;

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
    timeflow_capture_stop_stream(server);
    int exit_code;
    if (!process_has_exited(&server->flow_x64_process, &exit_code)) {
        server->flow_x64_ring.header->pause_request = 0;
        process_kill(&server->flow_x64_process);
    }
    timeflow_capture_stop(server);
    tf_screens_free(&server->flow_x64_screens);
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
    int64_t rate = 0;
    if (!protocol_optional_integer(args, "ring_mb", &has_size, &megabytes, error)
        || !protocol_optional_integer(args, "screen", &has_size, &rate, error)) {
        return false;
    }
    if (megabytes < 1 || megabytes > MAX_RING_MB) {
        error_set(error, "tamanho do anel invalido: de 1 a %lld MB", (long long)MAX_RING_MB);
        return false;
    }
    if (rate != 0 && rate != 30 && rate != 60) {
        error_set(error, "taxa de captura invalida: 30, 60 ou 0 (sem tela)");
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
    /* Without a frame marker there is nothing to tie a capture to: no screen. */
    if (!has_frame_marker(&server->flow_x64_map)) {
        rate = 0;
    }
    /* ring_mb is shared between the streams in the proportion of their rates */
    Str root = timeflow_x64_project_root(server->flow_x64_map.program);
    TimeflowRates rates = timeflow_rates_load(arena, root);
    int64_t ring_part = megabytes;
    if (rate > 0) {
        double ring_rate = rates.mb_s[TIMEFLOW_RATE_RING];
        int stream = rate == 30 ? TIMEFLOW_RATE_SCREEN_30 : TIMEFLOW_RATE_SCREEN_60;
        double screen = rates.mb_s[stream];
        ring_part = (int64_t)((double)megabytes * ring_rate / (ring_rate + screen));
        ring_part = ring_part < MIN_RING_PART_MB ? MIN_RING_PART_MB : ring_part;
        if (ring_part >= megabytes) {
            rate = 0;
            ring_part = megabytes;
        }
    }
    size_t screen_budget = (size_t)(megabytes - ring_part) << 20;
    /* before the program starts: reading the project takes a moment (nasm -E per unit) */
    Vec facts = timeflow_x64_facts(server, own, &server->flow_x64_map);

    process_set_environment_variable(STR_LIT("ASMDBG_TF_RING_MB"),
                                     str_format(arena, "%lld", (long long)ring_part));
    process_set_environment_variable(STR_LIT("ASMDBG_TF_NAME"), STR_LIT(""));
    process_set_environment_variable(STR_LIT("ASMDBG_TF_HOLD"), STR_LIT("1"));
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
    server->flow_x64_ring.header->attached = 1;
    const TfxHeader *header = server->flow_x64_ring.header;
    server->flow_x64_ring_bytes = header->chunk_size * header->chunk_count;
    tf_info_init(&server->flow_x64_info, own);
    server->flow_x64_info.ring = server->flow_x64_ring_bytes;
    tfx_build_info(&server->flow_x64_map, header->image_base, &server->flow_x64_info);
    timeflow_x64_add_facts(&server->flow_x64_info, &facts, &server->flow_x64_map,
                           header->image_base);
    vec_init(&server->flow_x64_pending_marks, own, sizeof(TimeflowLiveMark));
    vec_init(&server->flow_x64_outside, own, sizeof(TfxOutside));
    vec_init(&server->flow_x64_patched, own, sizeof(TfxOutside));
    server->has_flow_x64_verified = false;
    server->flow_x64_started = clock_seconds();
    server->flow_x64_paused_seconds = 0;
    server->flow_x64_paused_at = 0;
    server->flow_x64_screen_bytes = 0;
    timeflow_capture_start(server, (int)rate, screen_budget);

    const TfxMap *map = &server->flow_x64_map;
    *result = value_new_object(arena);
    protocol_set_unsigned(*result, arena, "pid", process_id(&server->flow_x64_process));
    protocol_set_unsigned(*result, arena, "ring", server->flow_x64_ring_bytes);
    protocol_set_unsigned(*result, arena, "chunks", header->chunk_count);
    protocol_set_unsigned(*result, arena, "chunk_size", header->chunk_size);
    protocol_set_unsigned(*result, arena, "instructions", map->instructions.count);
    protocol_set_unsigned(*result, arena, "blocks", map->blocks.count);
    protocol_set_unsigned(*result, arena, "unseen", map->unseen);
    protocol_set_unsigned(*result, arena, "facts", server->flow_x64_info.facts.count);
    protocol_set_bool(*result, arena, "has_frame", has_frame_marker(map));
    protocol_set_integer(*result, arena, "screen", rate);
    protocol_set_unsigned(*result, arena, "screen_budget", screen_budget);
    protocol_set_string(*result, arena, "program", program);
    protocol_set_unsigned(*result, arena, "thread", header->main_thread);
    protocol_set(*result, "rates", timeflow_rates_value(arena, &rates));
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

/* Ties the frame counter to the recording: the passes through the frame marker are frames
   first_frame, first_frame + 1, ... While the program waits at the marker it has counted
   the frame it is about to start, whose pass is not recorded yet; after the end every
   counted frame has its pass. Then the marks made while it ran get their ticks. */
static void number_frames(Server *server) {
    TfInfo *info = &server->flow_x64_info;
    if (info->frame_address == 0) {
        return;
    }
    TimeflowView view = { .recording = &server->flow_x64_recording, .info = info };
    const Vec *ticks = timeflow_frame_ticks(server, &view);
    const TfxHeader *header = server->flow_x64_ring.header;
    uint64_t counted = header->frames;
    uint64_t recorded = ticks->count + (header->paused != 0 ? 1 : 0);
    info->first_frame = counted + 1 > recorded ? counted + 1 - recorded : 0;
    /* Every mark is at or before the frame counted now, so all of them are placed here (or
       were dropped from the ring with their frame). */
    Vec *pending = &server->flow_x64_pending_marks;
    for (size_t i = 0; i < pending->count; i++) {
        TimeflowLiveMark *mark = vec_at(pending, i);
        uint64_t tick = UINT64_MAX;
        if (mark->frame >= info->first_frame && mark->frame - info->first_frame < ticks->count) {
            tick = *(uint64_t *)vec_at(ticks, (size_t)(mark->frame - info->first_frame));
        } else if (header->paused != 0 && mark->frame == counted) {
            tick = server->flow_x64_recording.now_tick;
        }
        if (tick != UINT64_MAX) {
            tf_info_set_mark(info, tick, mark->label);
        }
    }
    pending->count = 0;
}

/* Reads the ring into the server's recording (the program waits or has ended), with the
   memory found changed outside the recording at earlier pauses put back. `verify`: the
   program waits at the frame marker, so its memory is compared with the recording now. */
static bool read_recording(Server *server, bool verify, Error *error) {
    const TfxHeader *header = server->flow_x64_ring.header;
    Arena scratch;
    arena_init(&scratch, 64 * 1024);
    Vec fixes = timeflow_outside_rebase(server, &scratch, header->base_tick);
    forget_recording(server);
    uint64_t kept = header->sequence < header->chunk_count ? header->sequence
                                                           : header->chunk_count;
    uint64_t used = kept * header->chunk_size;
    uint64_t journal = used * 12;
    journal = journal < (1u << 20) ? (1u << 20) : journal > (1ull << 30) ? (1ull << 30) : journal;
    const Vec *outside = &server->flow_x64_outside;
    if (!tfx_ring_read_with(&server->flow_x64_ring, &server->flow_x64_map, (size_t)journal,
                            outside->items, outside->count, &server->flow_x64_recording,
                            &server->flow_x64_stats, error)) {
        arena_free(&scratch);
        return false;
    }
    for (size_t i = 0; i < fixes.count; i++) {
        const TfxOutside *fix = vec_at(&fixes, i);
        tf_recording_patch_base(&server->flow_x64_recording, fix->address, fix->bytes,
                                fix->size);
    }
    arena_free(&scratch);
    server->has_flow_x64_recording = true;
    number_frames(server);
    if (verify) {
        timeflow_outside_verify(server);
    }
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
    bool is_waiting = server->flow_x64_ring.header->paused != 0;
    if (is_waiting && server->flow_x64_paused_at == 0) {
        server->flow_x64_paused_at = clock_seconds();
    }
    if (!read_recording(server, is_waiting, error)) {
        return false;
    }
    if (is_waiting) {
        timeflow_rates_measure(server, arena, server->flow_x64_paused_at);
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
    TfxHeader *header = server->flow_x64_ring.header;
    header->pause_request = 0;
    /* Waits until the program left the marker: a pause asked right after would otherwise
       see it still waiting there (the runtime looks at the request once a millisecond or
       so) and read the same frame again. */
    double deadline = clock_seconds() + RESUME_WAIT_S;
    int exit_code;
    while (header->paused != 0 && clock_seconds() < deadline
           && !process_has_exited(&server->flow_x64_process, &exit_code)) {
        clock_sleep(0.001);
    }
    if (server->flow_x64_paused_at != 0) {
        server->flow_x64_paused_seconds += clock_seconds() - server->flow_x64_paused_at;
        server->flow_x64_paused_at = 0;
    }
    *result = value_new_object(arena);
    protocol_set_bool(*result, arena, "resumed", true);
    return true;
}

/* Reads the recording of a program that is still running away from its frame marker: its
   main thread is suspended where it is and the record pointer comes from its TLS slot, so
   everything up to the last complete record is read. The pointer is taken only while the
   runtime is not moving to the next chunk and it points into the current chunk (after the
   move, until the instrumentation stores it back, it still points into the old one);
   otherwise the thread runs a moment and is stopped again. The thread stays suspended in
   `thread` (the caller ends the program, then resumes it to close the handles). */
static bool read_suspended(Server *server, RemoteThread *thread, Error *error) {
    TfxHeader *header = server->flow_x64_ring.header;
    uint32_t pid = process_id(&server->flow_x64_process);
    uint64_t pointer = 0;
    uint64_t start = 0;
    for (int attempt = 0; attempt < STOP_ATTEMPTS; attempt++) {
        if (!remote_thread_suspend(pid, header->main_thread, thread, error)) {
            return false;
        }
        if (!remote_thread_tls_slot(thread, TFX_SLOT_POINTER, &pointer, error)) {
            remote_thread_resume(thread);
            return false;
        }
        start = header->view + header->chunk_offset
                         + header->current * (header->chunk_size + TFX_GUARD_BYTES);
        if (header->switching == 0 && pointer >= start
            && pointer <= start + header->chunk_size) {
            header->position = pointer;
            return read_recording(server, false, error);
        }
        remote_thread_resume(thread);
        clock_sleep(0.001);
    }
    error_set(error, "a gravacao nao ficou estavel para ler (o programa trocava de pedaco: "
              "registro em 0x%llx, pedaco atual em 0x%llx, troca %u)",
              (unsigned long long)pointer, (unsigned long long)start, header->switching);
    return false;
}

bool timeflow_x64_stop(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                       Value **result, Error *error) {
    if (!require_program(server, error)) {
        return false;
    }
    /* Read at the frame marker if it gets there soon, so the recording ends exactly;
       without one (or when it does not come back to it), where the main thread is. */
    TfxHeader *header = server->flow_x64_ring.header;
    bool has_marker = server->flow_x64_info.frame_address != 0;
    int exit_code;
    RemoteThread thread = { 0 };
    bool is_read = false;
    bool is_waiting = false;
    if (has_marker && wait_for_pause(server, (int64_t)STOP_WAIT_MS)) {
        is_waiting = header->paused != 0;
        if (is_waiting && server->flow_x64_paused_at == 0) {
            server->flow_x64_paused_at = clock_seconds();
        }
        if (!read_recording(server, is_waiting, error)) {
            return false;
        }
        is_read = true;
    } else if (process_has_exited(&server->flow_x64_process, &exit_code)) {
        if (!read_recording(server, false, error)) {
            return false;
        }
        is_read = true;
    } else if (!read_suspended(server, &thread, error)) {
        remote_thread_resume(&thread);
        return false;
    } else {
        is_read = true;
        timeflow_rates_measure(server, arena, clock_seconds());
    }
    if (is_waiting) {
        timeflow_rates_measure(server, arena, server->flow_x64_paused_at);
    }
    timeflow_capture_stop_stream(server);
    if (!process_has_exited(&server->flow_x64_process, &exit_code)) {
        process_kill(&server->flow_x64_process);
        Error ignored;
        (void)process_wait(&server->flow_x64_process, &exit_code, &ignored);
    }
    remote_thread_resume(&thread);
    /* After the end: a PrintWindow in progress waits for the window, which is gone now. */
    timeflow_capture_stop(server);
    *result = program_status(server, arena);
    if (is_read && server->has_flow_x64_recording) {
        protocol_set(*result, "read", read_value(server, arena));
    }
    return true;
}

/* ------------------------------------------------------------------ live (phase FX3b) */

bool timeflow_x64_live(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error) {
    bool has_after;
    int64_t after = -1;
    bool has_size;
    int64_t max_width = 0;
    int64_t max_height = 0;
    if (!require_program(server, error)
        || !protocol_optional_integer(args, "after", &has_after, &after, error)
        || !protocol_optional_integer(args, "max_width", &has_size, &max_width, error)
        || !protocol_optional_integer(args, "max_height", &has_size, &max_height, error)) {
        return false;
    }
    const TfxHeader *header = server->flow_x64_ring.header;
    *result = program_status(server, arena);
    protocol_set(*result, "seconds",
                 value_new_float(arena, clock_seconds() - server->flow_x64_started));
    uint64_t started = header->sequence;
    uint64_t kept = started < header->chunk_count ? started : header->chunk_count;
    protocol_set_unsigned(*result, arena, "ring", server->flow_x64_ring_bytes);
    protocol_set_unsigned(*result, arena, "ring_used", kept * header->chunk_size);
    protocol_set_bool(*result, arena, "ring_wrapped", started > header->chunk_count);
    protocol_set_integer(*result, arena, "screen", server->flow_x64_screen_rate);
    protocol_set_string(*result, arena, "capture_method",
                        server->flow_x64_capture_streams ? STR_LIT("stream")
                                                         : STR_LIT("printwindow"));
    protocol_set_unsigned(*result, arena, "marks", server->flow_x64_pending_marks.count);
    mutex_lock(&server->flow_x64_capture_lock);
    const TfScreens *screens = &server->flow_x64_screens;
    protocol_set_unsigned(*result, arena, "captures", tf_screens_count(screens));
    protocol_set_unsigned(*result, arena, "captures_taken", server->flow_x64_captures_taken);
    protocol_set_unsigned(*result, arena, "captures_skipped", server->flow_x64_captures_skipped);
    protocol_set_unsigned(*result, arena, "capture_failures", server->flow_x64_capture_failures);
    protocol_set_unsigned(*result, arena, "captures_dropped", screens->dropped);
    protocol_set_unsigned(*result, arena, "screen_used", screens->used);
    protocol_set_unsigned(*result, arena, "screen_budget", screens->budget);
    double average = server->flow_x64_captures_taken > 0
                         ? server->flow_x64_capture_seconds * 1000.0
                               / (double)server->flow_x64_captures_taken
                         : 0;
    protocol_set(*result, "capture_ms", value_new_float(arena, average));
    const TfCapture *last = tf_screens_last(screens);
    if (last != nullptr && (after < 0 || last->frame > (uint64_t)after)) {
        protocol_set(*result, "capture",
                     timeflow_capture_value(arena, last, max_width, max_height, true));
    }
    mutex_unlock(&server->flow_x64_capture_lock);
    return true;
}

bool timeflow_x64_mark(Server *server, Arena *arena, const Value *args, Value **result,
                       Error *error) {
    if (!require_program(server, error)) {
        return false;
    }
    if (server->flow_x64_info.frame_address == 0) {
        error_set(error, "sem marcador de frame: marque depois de pausar");
        return false;
    }
    TimeflowLiveMark *mark = vec_push(&server->flow_x64_pending_marks);
    mark->frame = server->flow_x64_ring.header->frames;
    mark->label = str_copy(&server->flow_x64_arena,
                           protocol_optional_string(args, "label", STR_LIT("")));
    *result = value_new_object(arena);
    protocol_set_unsigned(*result, arena, "frame", mark->frame);
    protocol_set_unsigned(*result, arena, "pending", server->flow_x64_pending_marks.count);
    return true;
}

bool timeflow_x64_suggest(Server *server, Arena *arena, [[maybe_unused]] const Value *args,
                          Value **result, Error *error) {
    if (!server->has_project) {
        error_set(error, "nenhum projeto aberto");
        return false;
    }
    Vec units;
    if (!workspace_units(server, arena, &units, error)) {
        return false;
    }
    Vec tables;
    vec_init(&tables, arena, sizeof(NasmSymbolTable));
    for (size_t u = 0; u < units.count; u++) {
        NasmSymbolTable *table = vec_push(&tables);
        Error ignored;
        if (!nasm_load_unit(arena, vec_at(&units, u), table, &ignored)) {
            tables.count -= 1;
        }
    }
    Program program;
    program_init(&program, arena, &server->project, &tables);
    Vec candidates;
    frame_marker_candidates(&program, arena, &candidates);
    if (candidates.count == 0) {
        *result = value_new_null(arena);
        return true;
    }
    /* the best one at the top (as before FX4e), every loop in `candidates` */
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < candidates.count; i++) {
        const FrameMarker *marker = vec_at(&candidates, i);
        Value *item = value_new_object(arena);
        protocol_set_string(item, arena, "file", file_full_path(arena, marker->site.file));
        protocol_set_integer(item, arena, "line", marker->site.line);
        protocol_set_string(item, arena, "label", marker->label);
        protocol_set_string_or_null(item, arena, "shows", marker->shown);
        protocol_set_unsigned(item, arena, "span", marker->span);
        value_array_push(list, item);
    }
    *result = value_copy(arena, value_array_at(list, 0));
    value_object_set(*result, STR_LIT("candidates"), list);
    return true;
}
