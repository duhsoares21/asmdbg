/*
 * tests/test_value.c — building and looking up Value trees.
 */
#include "base/value.h"
#include "tests/check.h"

static void test_object_members(void) {
    Arena arena;
    arena_init(&arena, 1024);
    Value *object = value_new_object(&arena);
    value_object_set(object, STR_LIT("id"), value_new_integer(&arena, 7));
    value_object_set(object, STR_LIT("name"), value_new_string(&arena, STR_LIT("rsp")));
    value_object_set(object, STR_LIT("id"), value_new_integer(&arena, 8));

    CHECK(object->members.count == 2);
    Value *id = value_object_get(object, STR_LIT("id"));
    CHECK(id != nullptr && id->kind == VALUE_INTEGER && id->integer == 8);
    ValueMember *first = vec_at(&object->members, 0);
    CHECK_STR(first->key, STR_LIT("id"));
    CHECK(value_object_get(object, STR_LIT("missing")) == nullptr);
    arena_free(&arena);
}

static void test_array_items(void) {
    Arena arena;
    arena_init(&arena, 1024);
    Value *array = value_new_array(&arena);
    for (int i = 0; i < 20; i++) {
        value_array_push(array, value_new_integer(&arena, i * i));
    }
    CHECK(array->items.count == 20);
    CHECK(value_array_at(array, 19)->integer == 361);
    arena_free(&arena);
}

static void test_unsigned_integers(void) {
    Arena arena;
    arena_init(&arena, 1024);
    Value *small = value_new_unsigned(&arena, 42);
    CHECK(!small->is_unsigned && small->integer == 42);
    Value *large = value_new_unsigned(&arena, UINT64_MAX);
    CHECK(large->is_unsigned && (uint64_t)large->integer == UINT64_MAX);
    arena_free(&arena);
}

int main(void) {
    test_object_members();
    test_array_items();
    test_unsigned_integers();
    return check_exit_code();
}
