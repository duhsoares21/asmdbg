/*
 * test_intern.c — numbers in order of appearance, equal records found again, growth.
 */
#include "base/intern.h"

#include "check.h"

typedef struct {
    uint32_t left;
    uint32_t right;
} Pair;

static void test_numbers_follow_the_order_of_appearance(void) {
    Arena arena;
    arena_init(&arena, 1024);
    Intern pairs;
    intern_init(&pairs, &arena, sizeof(Pair));
    bool is_new;
    CHECK(intern_put(&pairs, &(Pair){ 1, 2 }, &is_new) == 0 && is_new);
    CHECK(intern_put(&pairs, &(Pair){ 2, 1 }, &is_new) == 1 && is_new);
    CHECK(intern_put(&pairs, &(Pair){ 1, 2 }, &is_new) == 0 && !is_new);
    CHECK(((const Pair *)intern_at(&pairs, 1))->left == 2);
    arena_free(&arena);
}

static void test_records_keep_their_numbers_when_it_grows(void) {
    Arena arena;
    arena_init(&arena, 1024);
    Intern pairs;
    intern_init(&pairs, &arena, sizeof(Pair));
    for (uint32_t i = 0; i < 10'000; i++) {
        CHECK(intern_put(&pairs, &(Pair){ i, i / 7 }, nullptr) == i);
    }
    for (uint32_t i = 0; i < 10'000; i++) {
        CHECK(intern_put(&pairs, &(Pair){ i, i / 7 }, nullptr) == i);
    }
    CHECK(pairs.records.count == 10'000);
    arena_free(&arena);
}

int main(void) {
    test_numbers_follow_the_order_of_appearance();
    test_records_keep_their_numbers_when_it_grows();
    return check_exit_code();
}
