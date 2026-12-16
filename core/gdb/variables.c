/*
 * gdb/variables.c — a frame's C variables and the inside of an expression. See variables.h.
 */
#include "gdb/variables.h"

#include <string.h>

#include "gdb/mi.h"

constexpr double VARIABLE_TIMEOUT = 30.0;

static bool ask(GdbSession *session, Arena *arena, Str command, MiRecord *answer, Error *error) {
    MiRecord ignored;
    return gdb_session_command(session, arena, command, VARIABLE_TIMEOUT,
                               answer != nullptr ? answer : &ignored, error);
}

static bool select_frame(GdbSession *session, Arena *arena, int level, Error *error) {
    return ask(session, arena, str_format(arena, "-stack-select-frame %d", level), nullptr, error);
}

static void select_first_frame(GdbSession *session, Arena *arena) {
    Error ignored;
    (void)select_frame(session, arena, 0, &ignored);
}

/* An expression's number (an address, a size); false when gdb cannot evaluate it. */
static bool number_of(GdbSession *session, Arena *arena, Str asked, uint64_t *number) {
    Str text;
    Error ignored;
    return gdb_session_evaluate(session, arena, asked, &text, &ignored) && text.length > 0
           && mi_number(text, number);
}

/* gdb's text, cut at the limit without splitting a UTF-8 character. */
static Str cut_value(Arena *arena, Str value) {
    if (value.length <= GDB_VARIABLE_VALUE_LIMIT) {
        return value;
    }
    size_t end = GDB_VARIABLE_VALUE_LIMIT;
    while (end > 0 && ((unsigned char)value.data[end] & 0xC0) == 0x80) {
        end -= 1;
    }
    return str_format(arena, "%.*s...", (int)end, value.data);
}

static bool is_pointer(Str type) {
    return str_ends_with(str_trim(type), STR_LIT("*"));
}

/* Structs, unions and arrays open; a pointer opens when it points to an object: not null, not
   a string (its value already shows the text), not void, not a function. */
static bool can_expand(Str type, Str value, bool is_aggregate) {
    if (is_aggregate) {
        return true;
    }
    Str trimmed = str_trim(type);
    uint64_t address;
    size_t at;
    return is_pointer(trimmed) && !str_ends_with(trimmed, STR_LIT("char *"))
           && !str_ends_with(trimmed, STR_LIT("void *")) && !str_find(trimmed, STR_LIT("("), &at)
           && !(mi_number(value, &address) && address == 0);
}

bool gdb_frame_variables(GdbSession *session, Arena *arena, int level, Vec *variables,
                         Error *error) {
    MiRecord typed;
    MiRecord whole;
    bool is_done = select_frame(session, arena, level, error)
                   && ask(session, arena, STR_LIT("-stack-list-variables --simple-values"), &typed,
                          error)
                   && ask(session, arena, STR_LIT("-stack-list-variables --all-values"), &whole,
                          error);
    select_first_frame(session, arena);
    if (!is_done) {
        return false;
    }
    vec_init(variables, arena, sizeof(GdbVariable));
    const Value *types = mi_member(typed.data, "variables");
    const Value *values = mi_member(whole.data, "variables");
    size_t count = types != nullptr && types->kind == VALUE_ARRAY ? types->items.count : 0;
    for (size_t i = 0; i < count; i++) {
        const Value *item = value_array_at(types, i);
        const Value *full = values != nullptr && values->kind == VALUE_ARRAY
                                    && i < values->items.count
                                ? value_array_at(values, i)
                                : item;
        GdbVariable *variable = vec_push(variables);
        variable->name = mi_string(item, "name");
        variable->expression = variable->name;
        variable->type = mi_string(item, "type");
        variable->value = cut_value(arena, mi_string(full, "value"));
        variable->is_argument = mi_member(item, "arg") != nullptr;
        /* --simple-values leaves the value out exactly for structs, unions and arrays */
        variable->can_expand = can_expand(variable->type, variable->value,
                                          mi_member(item, "value") == nullptr);
    }
    return true;
}

/* ------------------------------------------------------------------ one expression */

static void place(GdbSession *session, Arena *arena, const GdbVariableView *view,
                  GdbVariable *variable) {
    if (variable->expression.length == 0) {
        return;
    }
    Str expression = variable->expression;
    variable->has_address = number_of(
        session, arena, str_format(arena, "(unsigned long long)&(%.*s)", STR_PRINT(expression)),
        &variable->address);
    variable->has_size = number_of(
        session, arena, str_format(arena, "sizeof(%.*s)", STR_PRINT(expression)), &variable->size);
    variable->has_offset = view->has_block && variable->has_address
                           && variable->address >= view->block_address
                           && variable->address - view->block_address < view->block.length;
    variable->offset = variable->has_offset ? variable->address - view->block_address : 0;
}

/* The children first .. end - 1 of the variable object `parent`; anonymous members are
   replaced by their own children, all of them. Below an anonymous member, `holder` is the C
   expression of the object that holds it: gdb writes `(p).i` there even when p is a pointer. */
static void add_children(GdbSession *session, Arena *arena, GdbVariableView *view, Str parent,
                         size_t first, size_t end, bool has_range, Str holder) {
    Str quoted = mi_quote(arena, parent);
    Str command = has_range ? str_format(arena, "-var-list-children --all-values %.*s %zu %zu",
                                         STR_PRINT(quoted), first, end)
                            : str_format(arena, "-var-list-children --all-values %.*s",
                                         STR_PRINT(quoted));
    MiRecord answer;
    Error ignored;
    if (!ask(session, arena, command, &answer, &ignored)) {
        return;
    }
    const Value *children = mi_member(answer.data, "children");
    size_t count = children != nullptr && children->kind == VALUE_ARRAY ? children->items.count
                                                                       : 0;
    for (size_t i = 0; i < count; i++) {
        const Value *item = value_array_at(children, i);
        const Value *child = mi_member(item, "child");
        child = child != nullptr ? child : item;
        Str name = mi_string(child, "name");
        Str shown = mi_string(child, "exp");
        if (str_starts_with(shown, STR_LIT("<anonymous"))) {
            Str inner = holder.length > 0 ? holder : view->variable.expression;
            add_children(session, arena, view, name, 0, 0, false, inner);
            continue;
        }
        MiRecord path;
        Str quoted_child = mi_quote(arena, name);
        bool has_path = holder.length > 0
                        || ask(session, arena,
                               str_format(arena, "-var-info-path-expression %.*s",
                                          STR_PRINT(quoted_child)),
                               &path, &ignored);
        uint64_t children_count = 0;
        Str type = mi_string(child, "type");
        GdbVariable *variable = vec_push(&view->children);
        variable->name = shown;
        if (holder.length > 0) {
            const char *member = is_pointer(view->variable.type) && str_equal(
                                     holder, view->variable.expression) ? "->" : ".";
            variable->expression = str_format(arena, "(%.*s)%s%.*s", STR_PRINT(holder), member,
                                              STR_PRINT(shown));
        } else {
            variable->expression = has_path ? mi_string(path.data, "path_expr") : (Str){ 0 };
        }
        variable->type = type;
        variable->value = cut_value(arena, mi_string(child, "value"));
        bool has_children = mi_number(mi_string(child, "numchild"), &children_count)
                            && children_count > 0;
        variable->can_expand = variable->expression.length > 0
                               && can_expand(type, variable->value,
                                             has_children && !is_pointer(type));
        place(session, arena, view, variable);
    }
}

/* The bytes shown: the object a pointer points to, else the expression's own. */
static void read_block(GdbSession *session, Arena *arena, GdbVariableView *view) {
    const GdbVariable *self = &view->variable;
    uint64_t address = self->address;
    uint64_t size = self->size;
    bool has_block = self->has_address && self->has_size;
    if (is_pointer(self->type) && self->can_expand) {
        Str expression = self->expression;
        Str pointed = str_format(arena, "(unsigned long long)(%.*s)", STR_PRINT(expression));
        Str pointed_size = str_format(arena, "sizeof(*(%.*s))", STR_PRINT(expression));
        has_block = number_of(session, arena, pointed, &address)
                    && number_of(session, arena, pointed_size, &size);
    }
    size = size < GDB_VARIABLE_BLOCK_LIMIT ? size : GDB_VARIABLE_BLOCK_LIMIT;
    Str bytes;
    if (has_block && size > 0 && gdb_session_read_memory(session, arena, address, size, &bytes)) {
        view->has_block = true;
        view->block_address = address;
        view->block = bytes;
    }
}

bool gdb_variable_view(GdbSession *session, Arena *arena, int level, Str expression,
                       size_t first, size_t count, GdbVariableView *view, Error *error) {
    memset(view, 0, sizeof *view);
    vec_init(&view->children, arena, sizeof(GdbVariable));
    MiRecord created;
    Str quoted = mi_quote(arena, expression);
    if (!select_frame(session, arena, level, error)) {
        select_first_frame(session, arena);
        return false;
    }
    Error failure;
    if (!ask(session, arena, str_format(arena, "-var-create - * %.*s", STR_PRINT(quoted)),
             &created, &failure)) {
        select_first_frame(session, arena);
        error_set(error, "o gdb nao sabe o tipo de %.*s neste frame (sem informacao de "
                  "depuracao do C?): %s", STR_PRINT(expression), failure.message);
        return false;
    }
    Str object = mi_string(created.data, "name");
    Str type = mi_string(created.data, "type");
    if (str_starts_with(type, STR_LIT("<"))) {
        /* "<data variable, no debug info>": an asm label or a library symbol */
        Str quoted_object = mi_quote(arena, object);
        (void)ask(session, arena, str_format(arena, "-var-delete %.*s", STR_PRINT(quoted_object)),
                  nullptr, &failure);
        select_first_frame(session, arena);
        error_set(error, "%.*s nao tem tipo do C (%.*s)", STR_PRINT(expression), STR_PRINT(type));
        return false;
    }
    uint64_t total = 0;
    GdbVariable *self = &view->variable;
    self->name = expression;
    self->expression = expression;
    self->type = type;
    self->value = cut_value(arena, mi_string(created.data, "value"));
    bool has_children = mi_number(mi_string(created.data, "numchild"), &total) && total > 0;
    self->can_expand = can_expand(self->type, self->value, has_children && !is_pointer(self->type));
    GdbVariableView unplaced = { 0 };
    place(session, arena, &unplaced, self);
    read_block(session, arena, view);
    view->total = (size_t)total;
    size_t end = first + count < view->total ? first + count : view->total;
    view->has_more = end < view->total;
    if (self->can_expand && first < end) {
        add_children(session, arena, view, object, first, end, true, (Str){ 0 });
    }
    Error ignored;
    Str quoted_object = mi_quote(arena, object);
    (void)ask(session, arena, str_format(arena, "-var-delete %.*s", STR_PRINT(quoted_object)),
              nullptr, &ignored);
    select_first_frame(session, arena);
    return true;
}
