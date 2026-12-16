/*
 * server/protocol.h — the pieces of a request and of an answer.
 *
 * A request is {"id": N, "cmd": "name", "args": {...}}; each command reads its arguments
 * from the args object with these functions, which also say what is wrong with them. Python
 * called the command with the args as keyword arguments, so a missing required argument
 * fails and an argument set to null takes the default.
 *
 * The answer is a Value object built with the set functions below, which keep the order the
 * members are set in (the order the Python dicts had).
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/value.h"
#include "base/vec.h"

/* A required string argument. */
[[nodiscard]] bool protocol_string(const Value *args, const char *name, Str *value,
                                   Error *error);

/* An optional string argument: `fallback` when absent or null. */
Str protocol_optional_string(const Value *args, const char *name, Str fallback);

/* A required integer argument (a number, or a string with a decimal number, as Python's
   int() accepts). */
[[nodiscard]] bool protocol_integer(const Value *args, const char *name, int64_t *value,
                                    Error *error);

/* An optional integer argument; false when absent or null. Fails on a value that is not a
   number. */
[[nodiscard]] bool protocol_optional_integer(const Value *args, const char *name, bool *is_set,
                                             int64_t *value, Error *error);

bool protocol_optional_bool(const Value *args, const char *name, bool fallback);

/* An optional list of strings (Str), empty when absent or null. */
Vec protocol_string_list(Arena *arena, const Value *args, const char *name);

/* The argument as it came, or nullptr. */
const Value *protocol_value(const Value *args, const char *name);

void protocol_set(Value *object, const char *key, Value *value);
void protocol_set_string(Value *object, Arena *arena, const char *key, Str text);
/* null when `text` is empty. */
void protocol_set_string_or_null(Value *object, Arena *arena, const char *key, Str text);
void protocol_set_integer(Value *object, Arena *arena, const char *key, int64_t number);
void protocol_set_unsigned(Value *object, Arena *arena, const char *key, uint64_t number);
void protocol_set_bool(Value *object, Arena *arena, const char *key, bool flag);
void protocol_set_null(Value *object, Arena *arena, const char *key);

/* A list of strings as a JSON array. */
Value *protocol_string_array(Arena *arena, const Vec *strings);

/* The bytes as lower-case hex (Python's bytes.hex()). */
Str protocol_hex(Arena *arena, Str bytes);

/* The bytes in base64 (RFC 4648, with padding), for screens and fonts. */
Str protocol_base64(Arena *arena, Str bytes);
