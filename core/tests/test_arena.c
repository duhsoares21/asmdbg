/*
 * tests/test_arena.c — allocation, alignment, large blocks and growing in place.
 */
#include <stdalign.h>
#include <stdint.h>
#include <string.h>

#include "base/arena.h"
#include "tests/check.h"

static void test_allocations_are_zeroed_and_aligned(void) {
    Arena arena;
    arena_init(&arena, 1024);
    for (size_t size = 1; size < 100; size += 7) {
        unsigned char *memory = arena_alloc(&arena, size);
        CHECK((uintptr_t)memory % alignof(max_align_t) == 0);
        bool all_zero = true;
        for (size_t i = 0; i < size; i++) {
            all_zero = all_zero && memory[i] == 0;
        }
        CHECK(all_zero);
        memset(memory, 0xAB, size);
    }
    arena_free(&arena);
}

static void test_allocation_larger_than_a_block(void) {
    Arena arena;
    arena_init(&arena, 64);
    char *small = arena_alloc(&arena, 16);
    char *large = arena_alloc(&arena, 10000);
    memset(large, 'x', 10000);
    CHECK(large[9999] == 'x');
    small[0] = 'y';
    CHECK(small[0] == 'y');
    arena_free(&arena);
}

static void test_grow_last_allocation_in_place(void) {
    Arena arena;
    arena_init(&arena, 1024);
    char *memory = arena_alloc(&arena, 16);
    memcpy(memory, "0123456789abcdef", 16);
    char *grown = arena_grow(&arena, memory, 16, 64);
    CHECK(grown == memory);
    CHECK(memcmp(grown, "0123456789abcdef", 16) == 0);
    CHECK(grown[16] == 0 && grown[63] == 0);
    arena_free(&arena);
}

static void test_grow_moves_when_not_last(void) {
    Arena arena;
    arena_init(&arena, 1024);
    char *first = arena_alloc(&arena, 8);
    memcpy(first, "abcdefgh", 8);
    arena_alloc(&arena, 8);
    char *grown = arena_grow(&arena, first, 8, 32);
    CHECK(grown != first);
    CHECK(memcmp(grown, "abcdefgh", 8) == 0);
    arena_free(&arena);
}

static void test_grow_beyond_the_block_moves(void) {
    Arena arena;
    arena_init(&arena, 128);
    char *memory = arena_alloc(&arena, 100);
    memset(memory, 'z', 100);
    char *grown = arena_grow(&arena, memory, 100, 1000);
    CHECK(memcmp(grown, memory, 100) == 0);
    CHECK(grown[999] == 0);
    arena_free(&arena);
}

int main(void) {
    test_allocations_are_zeroed_and_aligned();
    test_allocation_larger_than_a_block();
    test_grow_last_allocation_in_place();
    test_grow_moves_when_not_last();
    test_grow_beyond_the_block_moves();
    return check_exit_code();
}
