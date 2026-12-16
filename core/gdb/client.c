/*
 * gdb/client.c — gdb's process, its reader thread and the two queues. See client.h.
 */
#include "gdb/client.h"

#include <string.h>

#include "base/clock.h"
#include "toolchain/toolset.h"

/* One line of gdb's output waiting in a queue. Its memory is an arena of its own, so a
   message is freed alone when its reader is done with it; the Arena that owns the message
   is kept inside the message itself. */
struct GdbMessage {
    GdbMessage *next;
    Arena arena;
    Str line;
    bool has_token;
    uint64_t token;
};

static GdbMessage *message_new(Str line, const MiRecord *record) {
    Arena arena;
    arena_init(&arena, line.length + 256);
    GdbMessage *message = arena_alloc(&arena, sizeof *message);
    message->arena = arena;
    message->line = str_copy(&message->arena, line);
    message->has_token = record != nullptr && record->kind == MI_RESULT && record->has_token;
    message->token = record != nullptr ? record->token : 0;
    return message;
}

static void message_free(GdbMessage *message) {
    Arena arena = message->arena;
    arena_free(&arena);
}

static void queue_push(GdbQueue *queue, GdbMessage *message) {
    message->next = nullptr;
    if (queue->tail == nullptr) {
        queue->head = message;
    } else {
        queue->tail->next = message;
    }
    queue->tail = message;
}

/* Removes `message`, which follows `previous` (nullptr: it is the head). */
static void queue_remove(GdbQueue *queue, GdbMessage *previous, GdbMessage *message) {
    if (previous == nullptr) {
        queue->head = message->next;
    } else {
        previous->next = message->next;
    }
    if (queue->tail == message) {
        queue->tail = previous;
    }
}

static void queue_free(GdbQueue *queue) {
    GdbMessage *message = queue->head;
    while (message != nullptr) {
        GdbMessage *next = message->next;
        message_free(message);
        message = next;
    }
    *queue = (GdbQueue){ 0 };
}

/* ------------------------------------------------------------------ finding gdb */

bool gdb_find(Arena *arena, Str requested, Str *path) {
    if (requested.length > 0 && process_find_program(arena, requested, path)) {
        return true;
    }
    Str configured;
    if (process_environment_variable(arena, STR_LIT("ASMDBG_GDB"), &configured)
        && configured.length > 0 && process_find_program(arena, configured, path)) {
        return true;
    }
    Toolset toolset;
    toolset_resolve(arena, &toolset);
    if (toolset.paths[TOOL_GDB].length > 0) {
        *path = toolset.paths[TOOL_GDB];
        return true;
    }
    return process_find_program(arena, STR_LIT("gdb"), path);
}

/* ------------------------------------------------------------------ the reader thread */

static bool is_awaited(const GdbClient *client, uint64_t token) {
    for (size_t i = 0; i < client->awaited_count; i++) {
        if (client->awaited[i] == token) {
            return true;
        }
    }
    return false;
}

static void handle_line(GdbClient *client, Str line) {
    Arena scratch;
    arena_init(&scratch, 4096);
    MiRecord record;
    if (!mi_parse_line(&scratch, line, &record)) {
        arena_free(&scratch);
        return;
    }
    mutex_lock(&client->lock);
    bool is_answer = record.kind == MI_RESULT && record.has_token
                     && is_awaited(client, record.token);
    if (is_answer) {
        queue_push(&client->answers, message_new(line, &record));
        condition_wake_all(&client->changed);
    } else if (record.kind == MI_CONSOLE && client->capturing > 0) {
        str_builder_append(&client->console, record.text);
    }
    GdbListener listener = client->listener;
    void *context = client->listener_context;
    mutex_unlock(&client->lock);

    if (!is_answer) {
        /* The listener sees an event before anyone waiting for it does. */
        if (listener != nullptr) {
            listener(context, &record);
        }
        mutex_lock(&client->lock);
        queue_push(&client->events, message_new(line, &record));
        condition_wake_all(&client->changed);
        mutex_unlock(&client->lock);
    }
    arena_free(&scratch);
}

static void read_output(void *argument) {
    GdbClient *client = argument;
    Arena arena;                /* the line being assembled; this thread's alone */
    arena_init(&arena, 64 * 1024);
    Vec pending;
    vec_init(&pending, &arena, 1);
    char buffer[4096];
    for (;;) {
        size_t count = 0;
        Error error;
        if (!process_read(&client->process, buffer, sizeof buffer, &count, &error) || count == 0) {
            break;
        }
        for (size_t i = 0; i < count; i++) {
            if (buffer[i] != '\n') {
                *(char *)vec_push(&pending) = buffer[i];
                continue;
            }
            handle_line(client, (Str){ pending.items, pending.count });
            pending.count = 0;
            if (pending.capacity > 1024 * 1024) {      /* one huge line: give the memory back */
                arena_free(&arena);
                arena_init(&arena, 64 * 1024);
                vec_init(&pending, &arena, 1);
            }
        }
    }
    if (pending.count > 0) {
        handle_line(client, (Str){ pending.items, pending.count });
    }
    arena_free(&arena);

    mutex_lock(&client->lock);
    client->has_ended = true;
    queue_push(&client->events, message_new(STR_LIT(""), nullptr));    /* the exit event */
    condition_wake_all(&client->changed);
    mutex_unlock(&client->lock);
}

/* ------------------------------------------------------------------ starting and stopping */

bool gdb_client_start(GdbClient *client, Str gdb, Str working_directory,
                      const Str *environment, size_t environment_count, Error *error) {
    *client = (GdbClient){ 0 };
    mutex_init(&client->lock);
    condition_init(&client->changed);
    arena_init(&client->console_arena, 16 * 1024);
    str_builder_init(&client->console, &client->console_arena);
    Str arguments[] = { STR_LIT("-q"), STR_LIT("-nx"), STR_LIT("--interpreter=mi3") };
    ProcessCommand command = {
        .program = gdb,
        .arguments = arguments,
        .argument_count = sizeof arguments / sizeof arguments[0],
        .working_directory = working_directory,
        .environment = environment,
        .environment_count = environment_count,
    };
    if (!process_start(&command, &client->process, error)) {
        arena_free(&client->console_arena);
        return false;
    }
    thread_start(&client->reader, read_output, client);
    return true;
}

void gdb_client_set_listener(GdbClient *client, GdbListener listener, void *context) {
    mutex_lock(&client->lock);
    client->listener = listener;
    client->listener_context = context;
    mutex_unlock(&client->lock);
}

void gdb_client_close(GdbClient *client) {
    mutex_lock(&client->lock);
    bool has_ended = client->has_ended;
    mutex_unlock(&client->lock);
    if (!has_ended) {
        Arena arena;
        arena_init(&arena, 4096);
        MiRecord answer;
        Error error;
        (void)gdb_client_command(client, &arena, STR_LIT("-gdb-exit"), 5.0, &answer, &error);
        arena_free(&arena);
    }
    process_kill(&client->process);
    /* The program gdb ran may still hold gdb's output open (it inherited it), and then the
       reader never sees the end: its read is cancelled until it gives up. */
    for (;;) {
        mutex_lock(&client->lock);
        has_ended = client->has_ended;
        if (!has_ended) {
            condition_wait(&client->changed, &client->lock, 0.2);
            has_ended = client->has_ended;
        }
        mutex_unlock(&client->lock);
        if (has_ended) {
            break;
        }
        thread_cancel_io(&client->reader);
    }
    thread_join(&client->reader);
    process_close(&client->process);
    queue_free(&client->answers);
    queue_free(&client->events);
    arena_free(&client->console_arena);
}

/* ------------------------------------------------------------------ waiting */

static double deadline_of(double timeout) {
    return timeout < 0 ? -1.0 : clock_seconds() + timeout;
}

/* Waits for a change, holding the lock; false once the deadline has passed. */
static bool wait_for_change(GdbClient *client, double deadline) {
    if (deadline < 0) {
        condition_wait(&client->changed, &client->lock, 1.0);
        return true;
    }
    double left = deadline - clock_seconds();
    if (left <= 0) {
        return false;
    }
    condition_wait(&client->changed, &client->lock, left);
    return true;
}

static void forget_token(GdbClient *client, uint64_t token) {
    for (size_t i = 0; i < client->awaited_count; i++) {
        if (client->awaited[i] == token) {
            client->awaited[i] = client->awaited[--client->awaited_count];
            return;
        }
    }
}

/* Takes the answer with `token` from the queue, waiting for it; nullptr when the time runs
   out or gdb ends first. Called with the lock held. */
static GdbMessage *take_answer(GdbClient *client, uint64_t token, double deadline) {
    for (;;) {
        GdbMessage *previous = nullptr;
        for (GdbMessage *message = client->answers.head; message != nullptr;
             message = message->next) {
            if (message->token == token) {
                queue_remove(&client->answers, previous, message);
                return message;
            }
            previous = message;
        }
        if (client->has_ended || !wait_for_change(client, deadline)) {
            return nullptr;
        }
    }
}

bool gdb_client_command(GdbClient *client, Arena *arena, Str command, double timeout,
                        MiRecord *answer, Error *error) {
    mutex_lock(&client->lock);
    if (client->has_ended) {
        mutex_unlock(&client->lock);
        error_set(error, "gdb terminou");
        return false;
    }
    if (client->awaited_count == GDB_MAX_WAITERS) {
        mutex_unlock(&client->lock);
        error_set(error, "comandos demais esperando o gdb");
        return false;
    }
    uint64_t token = ++client->last_token;
    client->awaited[client->awaited_count++] = token;
    Str line = str_format(arena, "%llu%.*s\n", (unsigned long long)token, STR_PRINT(command));
    bool sent = process_write(&client->process, line, error);
    GdbMessage *message = sent ? take_answer(client, token, deadline_of(timeout)) : nullptr;
    forget_token(client, token);
    bool has_ended = client->has_ended;
    mutex_unlock(&client->lock);

    if (!sent) {
        return false;
    }
    if (message == nullptr) {
        if (has_ended) {
            error_set(error, "gdb terminou");
        } else {
            error_set(error, "gdb nao respondeu: %.*s", STR_PRINT(command));
        }
        return false;
    }
    /* The record points into the text it was parsed from, so the text moves to `arena`. */
    bool parsed = mi_parse_line(arena, str_copy(arena, message->line), answer);
    message_free(message);
    if (!parsed || answer->kind != MI_RESULT) {
        error_set(error, "resposta invalida do gdb a %.*s", STR_PRINT(command));
        return false;
    }
    if (str_equal(answer->class_name, STR_LIT("error"))) {
        Str message_text = mi_string(answer->data, "msg");
        if (message_text.length > 0) {
            error_set(error, "%.*s", STR_PRINT(message_text));
        } else {
            error_set(error, "erro em %.*s", STR_PRINT(command));
        }
        return false;
    }
    return true;
}

bool gdb_client_console(GdbClient *client, Arena *arena, Str command, double timeout, Str *text,
                        Error *error) {
    mutex_lock(&client->lock);
    client->capturing += 1;
    size_t start = client->console.length;
    mutex_unlock(&client->lock);

    Str quoted = mi_quote(arena, command);
    Str line = str_format(arena, "-interpreter-exec console %.*s", STR_PRINT(quoted));
    MiRecord answer;
    bool ok = gdb_client_command(client, arena, line, timeout, &answer, error);

    mutex_lock(&client->lock);
    /* The console text of a command arrives before its answer, so it is all here. */
    *text = str_copy(arena, str_slice(str_builder_result(&client->console), start,
                                      client->console.length));
    client->capturing -= 1;
    if (client->capturing == 0) {
        client->console.length = 0;
    }
    mutex_unlock(&client->lock);
    return ok;
}

bool gdb_client_wait_event(GdbClient *client, Arena *arena, GdbEventTest test, void *context,
                           double timeout, MiRecord *event) {
    double deadline = deadline_of(timeout);
    mutex_lock(&client->lock);
    for (;;) {
        while (client->events.head != nullptr) {
            GdbMessage *message = client->events.head;
            queue_remove(&client->events, nullptr, message);
            mutex_unlock(&client->lock);
            bool is_exit = message->line.length == 0;
            bool parsed = !is_exit && mi_parse_line(arena, str_copy(arena, message->line), event);
            message_free(message);
            if (is_exit) {
                *event = (MiRecord){ .kind = MI_EXIT, .class_name = STR_LIT("gdb-exited"),
                                     .data = value_new_object(arena) };
                return true;
            }
            if (parsed && (test == nullptr || test(context, event))) {
                return true;
            }
            mutex_lock(&client->lock);
        }
        if (!wait_for_change(client, deadline)) {
            mutex_unlock(&client->lock);
            return false;
        }
    }
}
