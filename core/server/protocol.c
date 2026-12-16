/*
 * server/protocol.c — the pieces of a request and of an answer. See protocol.h.
 */
#include "server/protocol.h"

#include <stdlib.h>

const Value *protocol_value(const Value *args, const char *name) {
    if (args == nullptr || args->kind != VALUE_OBJECT) {
        return nullptr;
    }
    const Value *value = value_object_get(args, str_from_cstr(name));
    return value != nullptr && value->kind != VALUE_NULL ? value : nullptr;
}

bool protocol_string(const Value *args, const char *name, Str *value, Error *error) {
    const Value *found = protocol_value(args, name);
    if (found == nullptr || found->kind != VALUE_STRING) {
        error_set(error, found == nullptr ? "falta o argumento '%s'" : "argumento '%s' invalido",
                  name);
        return false;
    }
    *value = found->string;
    return true;
}

Str protocol_optional_string(const Value *args, const char *name, Str fallback) {
    const Value *found = protocol_value(args, name);
    return found != nullptr && found->kind == VALUE_STRING ? found->string : fallback;
}

static bool integer_of(const Value *value, int64_t *number) {
    if (value->kind == VALUE_INTEGER) {
        *number = value->integer;
        return true;
    }
    if (value->kind == VALUE_STRING && value->string.length > 0 && value->string.length < 32) {
        char text[32];
        for (size_t i = 0; i < value->string.length; i++) {
            text[i] = value->string.data[i];
        }
        text[value->string.length] = '\0';
        char *end;
        *number = strtoll(text, &end, 10);
        return *end == '\0';
    }
    return false;
}

bool protocol_integer(const Value *args, const char *name, int64_t *value, Error *error) {
    const Value *found = protocol_value(args, name);
    if (found == nullptr) {
        error_set(error, "falta o argumento '%s'", name);
        return false;
    }
    if (!integer_of(found, value)) {
        error_set(error, "argumento '%s' invalido: precisa ser um numero", name);
        return false;
    }
    return true;
}

bool protocol_optional_integer(const Value *args, const char *name, bool *is_set,
                               int64_t *value, Error *error) {
    const Value *found = protocol_value(args, name);
    *is_set = found != nullptr;
    if (found != nullptr && !integer_of(found, value)) {
        error_set(error, "argumento '%s' invalido: precisa ser um numero", name);
        return false;
    }
    return true;
}

bool protocol_optional_bool(const Value *args, const char *name, bool fallback) {
    const Value *found = protocol_value(args, name);
    if (found == nullptr) {
        return fallback;
    }
    return found->kind == VALUE_BOOL      ? found->boolean
           : found->kind == VALUE_INTEGER ? found->integer != 0
           : found->kind == VALUE_STRING  ? found->string.length > 0
                                          : fallback;
}

Vec protocol_string_list(Arena *arena, const Value *args, const char *name) {
    Vec strings;
    vec_init(&strings, arena, sizeof(Str));
    const Value *found = protocol_value(args, name);
    for (size_t i = 0; found != nullptr && found->kind == VALUE_ARRAY && i < found->items.count;
         i++) {
        const Value *item = value_array_at(found, i);
        if (item->kind == VALUE_STRING) {
            *(Str *)vec_push(&strings) = item->string;
        }
    }
    return strings;
}

void protocol_set(Value *object, const char *key, Value *value) {
    value_object_set(object, str_from_cstr(key), value);
}

void protocol_set_string(Value *object, Arena *arena, const char *key, Str text) {
    protocol_set(object, key, value_new_string(arena, text));
}

void protocol_set_string_or_null(Value *object, Arena *arena, const char *key, Str text) {
    protocol_set(object, key, text.length > 0 ? value_new_string(arena, text)
                                              : value_new_null(arena));
}

void protocol_set_integer(Value *object, Arena *arena, const char *key, int64_t number) {
    protocol_set(object, key, value_new_integer(arena, number));
}

void protocol_set_unsigned(Value *object, Arena *arena, const char *key, uint64_t number) {
    protocol_set(object, key, value_new_unsigned(arena, number));
}

void protocol_set_bool(Value *object, Arena *arena, const char *key, bool flag) {
    protocol_set(object, key, value_new_bool(arena, flag));
}

void protocol_set_null(Value *object, Arena *arena, const char *key) {
    protocol_set(object, key, value_new_null(arena));
}

Value *protocol_string_array(Arena *arena, const Vec *strings) {
    Value *array = value_new_array(arena);
    for (size_t i = 0; i < strings->count; i++) {
        value_array_push(array, value_new_string(arena, *(Str *)vec_at(strings, i)));
    }
    return array;
}

Str protocol_base64(Arena *arena, Str bytes) {
    static const char DIGITS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t length = (bytes.length + 2) / 3 * 4;
    char *text = arena_alloc(arena, length + 1);
    const unsigned char *in = (const unsigned char *)bytes.data;
    size_t out = 0;
    for (size_t i = 0; i < bytes.length; i += 3) {
        uint32_t group = (uint32_t)in[i] << 16;
        group |= i + 1 < bytes.length ? (uint32_t)in[i + 1] << 8 : 0;
        group |= i + 2 < bytes.length ? (uint32_t)in[i + 2] : 0;
        text[out++] = DIGITS[(group >> 18) & 63];
        text[out++] = DIGITS[(group >> 12) & 63];
        text[out++] = i + 1 < bytes.length ? DIGITS[(group >> 6) & 63] : '=';
        text[out++] = i + 2 < bytes.length ? DIGITS[group & 63] : '=';
    }
    return (Str){ text, length };
}

Str protocol_hex(Arena *arena, Str bytes) {
    static const char DIGITS[] = "0123456789abcdef";
    char *text = arena_alloc(arena, bytes.length * 2 + 1);
    for (size_t i = 0; i < bytes.length; i++) {
        unsigned char byte = (unsigned char)bytes.data[i];
        text[2 * i] = DIGITS[byte >> 4];
        text[2 * i + 1] = DIGITS[byte & 15];
    }
    return (Str){ text, bytes.length * 2 };
}
