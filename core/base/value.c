/*
 * base/value.c — creating and walking Value trees.
 *
 * Member lookup is a linear search: the objects asmdbg handles have a handful of keys, and
 * a search over a short list is simpler and as fast as hashing.
 */
#include "base/value.h"

#include <assert.h>

static Value *new_value(Arena *arena, ValueKind kind) {
    Value *value = arena_alloc(arena, sizeof(Value));
    value->kind = kind;
    return value;
}

Value *value_new_null(Arena *arena) {
    return new_value(arena, VALUE_NULL);
}

Value *value_new_bool(Arena *arena, bool boolean) {
    Value *value = new_value(arena, VALUE_BOOL);
    value->boolean = boolean;
    return value;
}

Value *value_new_integer(Arena *arena, int64_t integer) {
    Value *value = new_value(arena, VALUE_INTEGER);
    value->integer = integer;
    return value;
}

Value *value_new_unsigned(Arena *arena, uint64_t integer) {
    Value *value = new_value(arena, VALUE_INTEGER);
    value->integer = (int64_t)integer;
    value->is_unsigned = integer > INT64_MAX;
    return value;
}

Value *value_new_float(Arena *arena, double number) {
    Value *value = new_value(arena, VALUE_FLOAT);
    value->number = number;
    return value;
}

Value *value_new_string(Arena *arena, Str string) {
    Value *value = new_value(arena, VALUE_STRING);
    value->string = string;
    return value;
}

Value *value_new_array(Arena *arena) {
    Value *value = new_value(arena, VALUE_ARRAY);
    vec_init(&value->items, arena, sizeof(Value *));
    return value;
}

Value *value_new_object(Arena *arena) {
    Value *value = new_value(arena, VALUE_OBJECT);
    vec_init(&value->members, arena, sizeof(ValueMember));
    return value;
}

void value_array_push(Value *array, Value *item) {
    assert(array->kind == VALUE_ARRAY);
    Value **slot = vec_push(&array->items);
    *slot = item;
}

Value *value_array_at(const Value *array, size_t index) {
    assert(array->kind == VALUE_ARRAY);
    Value **slot = vec_at(&array->items, index);
    return *slot;
}

void value_object_set(Value *object, Str key, Value *value) {
    assert(object->kind == VALUE_OBJECT);
    for (size_t i = 0; i < object->members.count; i++) {
        ValueMember *member = vec_at(&object->members, i);
        if (str_equal(member->key, key)) {
            member->value = value;
            return;
        }
    }
    ValueMember *member = vec_push(&object->members);
    *member = (ValueMember){ .key = key, .value = value };
}

Value *value_object_get(const Value *object, Str key) {
    assert(object->kind == VALUE_OBJECT);
    for (size_t i = 0; i < object->members.count; i++) {
        const ValueMember *member = vec_at(&object->members, i);
        if (str_equal(member->key, key)) {
            return member->value;
        }
    }
    return nullptr;
}
