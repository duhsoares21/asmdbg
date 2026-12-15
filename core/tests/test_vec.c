/*
 * tests/test_vec.c — pushing, reading back and growth.
 */
#include "base/vec.h"
#include "tests/check.h"

typedef struct {
    int line;
    int column;
} Position;

static void test_push_and_read_back(void) {
    Arena arena;
    arena_init(&arena, 256);
    Vec positions;
    vec_init(&positions, &arena, sizeof(Position));
    CHECK(positions.count == 0);

    for (int i = 0; i < 1000; i++) {
        Position *position = vec_push(&positions);
        CHECK(position->line == 0 && position->column == 0);
        position->line = i;
        position->column = i * 2;
    }
    CHECK(positions.count == 1000);

    Position *all = positions.items;
    bool all_match = true;
    for (int i = 0; i < 1000; i++) {
        all_match = all_match && all[i].line == i && all[i].column == i * 2;
    }
    CHECK(all_match);
    Position *last = vec_at(&positions, 999);
    CHECK(last->line == 999);
    arena_free(&arena);
}

int main(void) {
    test_push_and_read_back();
    return check_exit_code();
}
