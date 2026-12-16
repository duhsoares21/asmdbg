/*
 * server/bridge.c — the Python version of the server, for what is not in C yet. See
 * bridge.h.
 */
#include "server/bridge.h"

#include "base/file.h"
#include "base/json.h"

void bridge_init(Bridge *bridge) {
    *bridge = (Bridge){ 0 };
    mutex_init(&bridge->lock);
    arena_init(&bridge->arena, 64 * 1024);
}

static bool has_package(Arena *arena, Str folder) {
    return file_exists(file_join(arena, folder, STR_LIT("asmdbg\\__init__.py")));
}

/* Where the asmdbg package is: ASMDBG_ROOT, python\ next to the executable (installed), or
   the first folder above the executable that holds it (a clone). */
static Str find_root(Arena *arena) {
    Str root;
    if (process_environment_variable(arena, STR_LIT("ASMDBG_ROOT"), &root) && has_package(arena, root)) {
        return root;
    }
    Str folder = process_own_folder(arena);
    Str bundled = file_join(arena, folder, STR_LIT("python"));
    if (has_package(arena, bundled)) {
        return bundled;
    }
    for (Str up = folder; up.length > 0; up = file_folder_of(up)) {
        if (has_package(arena, up)) {
            return up;
        }
        if (str_equal(file_folder_of(up), up)) {
            break;
        }
    }
    return folder;
}

static Str find_python(Arena *arena, Str root) {
    Str python;
    if (process_environment_variable(arena, STR_LIT("ASMDBG_PYTHON"), &python)
        && file_exists(python)) {
        return python;
    }
    Str bundled = file_join(arena, process_own_folder(arena), STR_LIT("python\\python.exe"));
    if (file_exists(bundled)) {
        return bundled;
    }
    Str venv = file_join(arena, root, STR_LIT(".venv\\Scripts\\python.exe"));
    return file_exists(venv) ? venv : STR_LIT("python");
}

/* Reads from Python until a line holding `id` arrives (events before it are dropped). */
static bool read_answer(Bridge *bridge, Arena *arena, int id, Value **answer, Error *error) {
    StrBuilder pending;
    str_builder_init(&pending, arena);
    size_t line_start = 0;
    for (;;) {
        Str text = str_builder_result(&pending);
        for (size_t i = line_start; i < text.length; i++) {
            if (text.data[i] != '\n') {
                continue;
            }
            Str line = str_trim(str_slice(text, line_start, i));
            line_start = i + 1;
            Value *message;
            Error ignored;
            if (line.length == 0 || !json_parse(arena, line, &message, &ignored)
                || message->kind != VALUE_OBJECT) {
                continue;
            }
            const Value *message_id = value_object_get(message, STR_LIT("id"));
            if (message_id != nullptr && message_id->kind == VALUE_INTEGER
                && message_id->integer == id) {
                *answer = message;
                return true;
            }
        }
        char buffer[65536];
        size_t bytes_read;
        if (!process_read(&bridge->process, buffer, sizeof buffer, &bytes_read, error)) {
            return false;
        }
        if (bytes_read == 0) {
            error_set(error, "o servidor Python (documentacao e ferramentas) terminou");
            return false;
        }
        str_builder_append(&pending, (Str){ buffer, bytes_read });
    }
}

static bool start(Bridge *bridge, Error *error) {
    if (bridge->root.length == 0) {
        bridge->root = find_root(&bridge->arena);
        bridge->python = find_python(&bridge->arena, bridge->root);
    }
    Arena scratch;
    arena_init(&scratch, 4096);
    Str arguments[] = { STR_LIT("-m"), STR_LIT("asmdbg"), STR_LIT("serve") };
    /* The package of the clone or the installation, and UTF-8 on its pipes; Python inherits
       them with the rest of the environment. */
    process_set_environment_variable(STR_LIT("PYTHONPATH"), bridge->root);
    process_set_environment_variable(STR_LIT("PYTHONIOENCODING"), STR_LIT("utf-8"));
    ProcessCommand command = {
        .program = bridge->python,
        .arguments = arguments,
        .argument_count = 3,
        .working_directory = bridge->root,
    };
    bool is_started = process_start(&command, &bridge->process, error);
    arena_free(&scratch);
    if (!is_started) {
        error_prefix(error, "documentacao e ferramentas precisam do Python do asmdbg");
        return false;
    }
    bridge->is_running = true;
    return true;
}

static bool exchange(Bridge *bridge, Arena *arena, Str command, const Value *args,
                     Value **answer, Error *error) {
    int id = ++bridge->next_id;
    Value *request = value_new_object(arena);
    value_object_set(request, STR_LIT("id"), value_new_integer(arena, id));
    value_object_set(request, STR_LIT("cmd"), value_new_string(arena, command));
    if (args != nullptr) {
        value_object_set(request, STR_LIT("args"), (Value *)args);
    }
    StrBuilder line;
    str_builder_init(&line, arena);
    json_write(&line, request, 0);
    str_builder_append_char(&line, '\n');
    return process_write(&bridge->process, str_builder_result(&line), error)
           && read_answer(bridge, arena, id, answer, error);
}

static void stop(Bridge *bridge) {
    if (bridge->is_running) {
        process_kill(&bridge->process);
        process_close(&bridge->process);
        bridge->is_running = false;
    }
}

bool bridge_call(Bridge *bridge, Arena *arena, Str command, const Value *args, Value **result,
                 Error *error) {
    mutex_lock(&bridge->lock);
    Value *answer = nullptr;
    bool is_done = (bridge->is_running || start(bridge, error))
                   && exchange(bridge, arena, command, args, &answer, error);
    if (!is_done && bridge->is_running) {
        /* A Python that died (or stopped answering) is started again on the next call. */
        stop(bridge);
    }
    mutex_unlock(&bridge->lock);
    if (!is_done) {
        return false;
    }
    const Value *ok = value_object_get(answer, STR_LIT("ok"));
    if (ok == nullptr || ok->kind != VALUE_BOOL || !ok->boolean) {
        const Value *message = value_object_get(answer, STR_LIT("error"));
        error_set(error, "%.*s",
                  STR_PRINT(message != nullptr && message->kind == VALUE_STRING ? message->string
                                                                                : STR_LIT("erro")));
        return false;
    }
    *result = value_object_get(answer, STR_LIT("result"));
    if (*result == nullptr) {
        *result = value_new_null(arena);
    }
    return true;
}

void bridge_close(Bridge *bridge) {
    mutex_lock(&bridge->lock);
    stop(bridge);
    mutex_unlock(&bridge->lock);
    arena_free(&bridge->arena);
}
