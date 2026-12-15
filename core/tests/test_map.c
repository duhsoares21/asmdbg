/*
 * tests/test_map.c — lookups, replacement, growth and insertion order.
 */
#include "base/map.h"
#include "tests/check.h"

static void test_put_and_get(void) {
    Arena arena;
    arena_init(&arena, 1024);
    Map map;
    map_init(&map, &arena);
    CHECK(map_get(&map, STR_LIT("main")) == nullptr);

    int main_address = 0x1000;
    int loop_address = 0x1020;
    map_put(&map, STR_LIT("main"), &main_address);
    map_put(&map, STR_LIT("loop"), &loop_address);
    CHECK(map_get(&map, STR_LIT("main")) == &main_address);
    CHECK(map_get(&map, STR_LIT("loop")) == &loop_address);
    CHECK(map_get(&map, STR_LIT("Main")) == nullptr);
    arena_free(&arena);
}

static void test_replacing_keeps_the_original_position(void) {
    Arena arena;
    arena_init(&arena, 1024);
    Map map;
    map_init(&map, &arena);
    int values[3] = { 1, 2, 3 };
    map_put(&map, STR_LIT("a"), &values[0]);
    map_put(&map, STR_LIT("b"), &values[1]);
    map_put(&map, STR_LIT("a"), &values[2]);

    CHECK(map.entries.count == 2);
    MapEntry *first = vec_at(&map.entries, 0);
    CHECK_STR(first->key, STR_LIT("a"));
    CHECK(first->value == &values[2]);
    arena_free(&arena);
}

static void test_many_keys_in_insertion_order(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    Map map;
    map_init(&map, &arena);
    constexpr int KEY_COUNT = 10000;
    int *numbers = arena_alloc(&arena, KEY_COUNT * sizeof(int));
    for (int i = 0; i < KEY_COUNT; i++) {
        numbers[i] = i;
        map_put(&map, str_format(&arena, "symbol_%d", i), &numbers[i]);
    }
    CHECK(map.entries.count == KEY_COUNT);

    bool all_found = true;
    bool in_order = true;
    for (int i = 0; i < KEY_COUNT; i++) {
        int *found = map_get(&map, str_format(&arena, "symbol_%d", i));
        all_found = all_found && found != nullptr && *found == i;
        MapEntry *entry = vec_at(&map.entries, (size_t)i);
        in_order = in_order && *(int *)entry->value == i;
    }
    CHECK(all_found);
    CHECK(in_order);
    CHECK(map_get(&map, STR_LIT("symbol_10000")) == nullptr);
    arena_free(&arena);
}

int main(void) {
    test_put_and_get();
    test_replacing_keeps_the_original_position();
    test_many_keys_in_insertion_order();
    return check_exit_code();
}
