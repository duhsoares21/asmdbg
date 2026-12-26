/*
 * license/store.c — see store.h.
 */
#include "license/store.h"

#include "base/clock.h"
#include "base/file.h"
#include "base/json.h"
#include "base/value.h"

static const char FILE_NAME[] = "license.json";

static Str text_member(const Value *object, const char *name) {
    const Value *value = value_object_get(object, str_from_cstr(name));
    return value != nullptr && value->kind == VALUE_STRING ? value->string : (Str){ 0 };
}

static int64_t integer_member(const Value *object, const char *name) {
    const Value *value = value_object_get(object, str_from_cstr(name));
    return value != nullptr && value->kind == VALUE_INTEGER ? value->integer : 0;
}

static bool bool_member(const Value *object, const char *name) {
    const Value *value = value_object_get(object, str_from_cstr(name));
    return value != nullptr && value->kind == VALUE_BOOL && value->boolean;
}

LicenseStore license_store_load(Arena *arena, Str folder) {
    Str text;
    Value *object;
    Error error;
    if (!file_read_all(arena, file_join(arena, folder, str_from_cstr(FILE_NAME)), &text, &error)
        || !json_parse(arena, text, &object, &error) || object->kind != VALUE_OBJECT) {
        return (LicenseStore){ 0 };
    }
    return (LicenseStore){
        .token = text_member(object, "token"),
        .key = text_member(object, "key"),
        .is_key_waiting = bool_member(object, "waiting"),
        .is_refused = bool_member(object, "refused"),
        .first_run = integer_member(object, "first_run"),
        .last_seen = integer_member(object, "last_seen"),
        .last_try = integer_member(object, "last_try"),
        .problem = text_member(object, "problem"),
    };
}

bool license_store_save(Arena *arena, Str folder, const LicenseStore *store, Error *error) {
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("token"), value_new_string(arena, store->token));
    value_object_set(object, STR_LIT("key"), value_new_string(arena, store->key));
    value_object_set(object, STR_LIT("waiting"), value_new_bool(arena, store->is_key_waiting));
    value_object_set(object, STR_LIT("refused"), value_new_bool(arena, store->is_refused));
    value_object_set(object, STR_LIT("first_run"), value_new_integer(arena, store->first_run));
    value_object_set(object, STR_LIT("last_seen"), value_new_integer(arena, store->last_seen));
    value_object_set(object, STR_LIT("last_try"), value_new_integer(arena, store->last_try));
    value_object_set(object, STR_LIT("problem"), value_new_string(arena, store->problem));
    StrBuilder text;
    str_builder_init(&text, arena);
    json_write(&text, object, 2);

    /* Written aside under a name no other process uses, then put in place at once. */
    Str path = file_join(arena, folder, str_from_cstr(FILE_NAME));
    Str part = str_format(arena, "%.*s.%llx.part", STR_PRINT(path),
                          (unsigned long long)clock_counter());
    if (!file_make_folders(folder, error) || !file_write_all(part, str_builder_result(&text), error)) {
        return false;
    }
    if (!file_replace(part, path, error)) {
        FileProblem problem;
        (void)file_delete(part, &problem);
        return false;
    }
    return true;
}
