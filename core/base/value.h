/*
 * base/value.h — a tree of values: what a JSON or TOML document holds once parsed.
 *
 * The protocol with the UI is JSON and the configuration files are TOML. Everything asmdbg
 * reads from TOML (strings, integers, booleans, arrays, tables) also exists in JSON, so both
 * parsers produce the same tree, and the code that reads configuration or requests walks
 * one kind of structure. Answers to the UI are built as a tree too and written out by
 * json_write.
 *
 * Objects keep their members in the order they appear (or were added), as Python dicts do.
 * All nodes live in the arena they were created in.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/str.h"
#include "base/vec.h"

typedef enum : uint8_t {
    VALUE_NULL,
    VALUE_BOOL,
    VALUE_INTEGER,
    VALUE_FLOAT,
    VALUE_STRING,
    VALUE_ARRAY,
    VALUE_OBJECT,
} ValueKind;

typedef struct Value Value;

typedef struct {
    Str key;
    Value *value;
} ValueMember;

struct Value {
    ValueKind kind;
    /* Integers above INT64_MAX (64-bit register values) set this; `integer` then holds the
       same 64 bits and must be read as uint64_t. */
    bool is_unsigned;
    union {
        bool boolean;
        int64_t integer;
        double number;
        Str string;
        Vec items;      /* VALUE_ARRAY: Value * */
        Vec members;    /* VALUE_OBJECT: ValueMember */
    };
};

Value *value_new_null(Arena *arena);
Value *value_new_bool(Arena *arena, bool boolean);
Value *value_new_integer(Arena *arena, int64_t integer);
Value *value_new_unsigned(Arena *arena, uint64_t integer);
Value *value_new_float(Arena *arena, double number);
Value *value_new_string(Arena *arena, Str string);  /* the text is not copied */
Value *value_new_array(Arena *arena);
Value *value_new_object(Arena *arena);

void value_array_push(Value *array, Value *item);

/* The item at `index` of an array; the index must be below `items.count`. */
Value *value_array_at(const Value *array, size_t index);

/* Sets the member `key` of an object, replacing its value if it already exists. */
void value_object_set(Value *object, Str key, Value *value);

/* The member `key` of an object, or nullptr if it has none. */
Value *value_object_get(const Value *object, Str key);

/* The member as text, or as a whole number: empty, or 0, when `object` is not an object or has
   no such member of that kind. */
Str value_object_text(const Value *object, Str key);
int64_t value_object_integer(const Value *object, Str key);

/* A deep copy of `value` (strings included) in `arena`, to keep a tree after the arena it
   was built in goes away. */
Value *value_copy(Arena *arena, const Value *value);
