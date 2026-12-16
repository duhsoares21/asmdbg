/*
 * server/variables.c — the C variables of the stopped program. See variables.h.
 */
#include "server/variables.h"

#include "gdb/variables.h"
#include "server/protocol.h"

constexpr int FRAME_LIMIT = 32;
constexpr int64_t DEFAULT_CHILD_COUNT = 128;
constexpr int64_t MAX_CHILD_COUNT = 1024;

static const char NO_C_IN_DOS[] = "variaveis do C nao existem na depuracao de DOS (.COM)";
static const char NOT_STOPPED[] = "o programa nao esta parado";
static const char WALKED_FRAME[] =
    "frame achado pela pilha do asm (sem informacao de depuracao do gdb): sem variaveis";
static const char NO_DEBUG_INFO[] = "sem informacao de depuracao do C neste frame";

static bool stopped_session(Server *server, Error *error) {
    if (server->has_dos || (server->has_project && project_is_dos(&server->project))) {
        error_set(error, "%s", NO_C_IN_DOS);
        return false;
    }
    if (!server->has_gdb || gdb_session_state(&server->gdb) != GDB_STATE_STOPPED) {
        error_set(error, "%s", NOT_STOPPED);
        return false;
    }
    return true;
}

static bool frame_level(const Value *args, int *level, Error *error) {
    bool is_set;
    int64_t number = 0;
    if (!protocol_optional_integer(args, "frame", &is_set, &number, error)) {
        return false;
    }
    if (number < 0 || number >= FRAME_LIMIT) {
        error_set(error, "frame invalido: %lld", (long long)number);
        return false;
    }
    *level = (int)number;
    return true;
}

static void set_number(Value *object, Arena *arena, const char *key, bool is_known,
                       uint64_t number) {
    if (is_known) {
        protocol_set_unsigned(object, arena, key, number);
    } else {
        protocol_set_null(object, arena, key);
    }
}

bool variables_of_frame(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error) {
    int level;
    Vec frames;
    if (!frame_level(args, &level, error) || !stopped_session(server, error)
        || !gdb_session_full_backtrace(&server->gdb, arena, FRAME_LIMIT, &frames, error)) {
        return false;
    }
    if ((size_t)level >= frames.count) {
        error_set(error, "frame %d nao existe", level);
        return false;
    }
    const GdbFrame *frame = vec_at(&frames, (size_t)level);
    Value *list = value_new_array(arena);
    Str note = { 0 };
    Vec variables;
    Error failure;
    if (!frame->is_from_gdb) {
        note = str_from_cstr(WALKED_FRAME);
    } else if (!gdb_frame_variables(&server->gdb, arena, level, &variables, &failure)) {
        note = str_from_cstr(NO_DEBUG_INFO);
    } else {
        for (size_t i = 0; i < variables.count; i++) {
            const GdbVariable *variable = vec_at(&variables, i);
            Value *entry = value_new_object(arena);
            protocol_set_string(entry, arena, "name", variable->name);
            protocol_set_string(entry, arena, "expr", variable->expression);
            protocol_set_string(entry, arena, "type", variable->type);
            protocol_set_string(entry, arena, "value", variable->value);
            protocol_set_bool(entry, arena, "arg", variable->is_argument);
            protocol_set_bool(entry, arena, "expand", variable->can_expand);
            value_array_push(list, entry);
        }
        note = variables.count == 0 && frame->file.length == 0 ? str_from_cstr(NO_DEBUG_INFO)
                                                               : (Str){ 0 };
    }
    *result = value_new_object(arena);
    protocol_set_integer(*result, arena, "frame", level);
    protocol_set_string_or_null(*result, arena, "func", frame->function);
    protocol_set_string(*result, arena, "where", gdb_frame_where(arena, frame));
    protocol_set(*result, "variables", list);
    protocol_set_string_or_null(*result, arena, "note", note);
    return true;
}

static Value *child_value(Arena *arena, const GdbVariable *variable) {
    Value *entry = value_new_object(arena);
    protocol_set_string(entry, arena, "name", variable->name);
    protocol_set_string(entry, arena, "expr", variable->expression);
    protocol_set_string(entry, arena, "type", variable->type);
    protocol_set_string(entry, arena, "value", variable->value);
    protocol_set_bool(entry, arena, "expand", variable->can_expand);
    set_number(entry, arena, "addr", variable->has_address, variable->address);
    set_number(entry, arena, "size", variable->has_size, variable->size);
    set_number(entry, arena, "offset", variable->has_offset, variable->offset);
    return entry;
}

bool variables_view(Server *server, Arena *arena, const Value *args, Value **result,
                    Error *error) {
    Str expression;
    int level;
    bool is_set;
    int64_t first = 0;
    int64_t count = DEFAULT_CHILD_COUNT;
    if (!protocol_string(args, "expr", &expression, error) || !frame_level(args, &level, error)
        || !protocol_optional_integer(args, "first", &is_set, &first, error)
        || !protocol_optional_integer(args, "count", &is_set, &count, error)
        || !stopped_session(server, error)) {
        return false;
    }
    if (!is_set) {
        count = DEFAULT_CHILD_COUNT;
    }
    if (first < 0 || count < 0 || count > MAX_CHILD_COUNT) {
        error_set(error, "faixa de filhos invalida");
        return false;
    }
    GdbVariableView view;
    if (!gdb_variable_view(&server->gdb, arena, level, str_trim(expression), (size_t)first,
                           (size_t)count, &view, error)) {
        return false;
    }
    const GdbVariable *self = &view.variable;
    *result = value_new_object(arena);
    protocol_set_string(*result, arena, "expr", self->expression);
    protocol_set_string(*result, arena, "type", self->type);
    protocol_set_string(*result, arena, "value", self->value);
    protocol_set_bool(*result, arena, "expand", self->can_expand);
    set_number(*result, arena, "addr", self->has_address, self->address);
    set_number(*result, arena, "size", self->has_size, self->size);
    if (view.has_block) {
        Value *block = value_new_object(arena);
        protocol_set_unsigned(block, arena, "addr", view.block_address);
        protocol_set_string(block, arena, "hex", protocol_hex(arena, view.block));
        protocol_set(*result, "block", block);
    } else {
        protocol_set_null(*result, arena, "block");
    }
    Value *children = value_new_array(arena);
    for (size_t i = 0; i < view.children.count; i++) {
        value_array_push(children, child_value(arena, vec_at(&view.children, i)));
    }
    protocol_set(*result, "children", children);
    protocol_set_unsigned(*result, arena, "total", view.total);
    protocol_set_bool(*result, arena, "more", view.has_more);
    return true;
}
