/*
 * tests/test_vector_state.c — putting the vector registers together (base/vector_state.h).
 * Reading a real thread is tested through the server (tests/test_core_vectors.py).
 */
#include "base/vector_state.h"

#include <string.h>

#include "tests/check.h"

/* Bytes that tell the part and the place apart. */
static void fill(uint8_t *bytes, size_t size, uint8_t part) {
    for (size_t i = 0; i < size; i++) {
        bytes[i] = (uint8_t)(part + i / 16 + 7 * i);
    }
}

static void test_avx512_parts(void) {
    static uint8_t xmm[16 * 16], ymm_high[16 * 16], masks[8 * 8], zmm_high[16 * 32];
    static uint8_t zmm_upper[16 * 64];
    fill(xmm, sizeof xmm, 1);
    fill(ymm_high, sizeof ymm_high, 40);
    fill(masks, sizeof masks, 80);
    fill(zmm_high, sizeof zmm_high, 120);
    fill(zmm_upper, sizeof zmm_upper, 200);
    static VectorState state;
    vector_state_compose(&state, (VectorFeatures){ true, true },
                         &(VectorParts){ xmm, ymm_high, masks, zmm_high, zmm_upper });
    CHECK(memcmp(state.registers[9], xmm + 9 * 16, 16) == 0);
    CHECK(memcmp(state.registers[9] + 16, ymm_high + 9 * 16, 16) == 0);
    CHECK(memcmp(state.registers[9] + 32, zmm_high + 9 * 32, 32) == 0);
    CHECK(memcmp(state.registers[16], zmm_upper, 64) == 0);
    CHECK(memcmp(state.registers[31], zmm_upper + 15 * 64, 64) == 0);
    CHECK(memcmp(&state.masks[7], masks + 7 * 8, 8) == 0);
}

static void test_initial_parts_are_zero(void) {
    static uint8_t xmm[16 * 16];
    fill(xmm, sizeof xmm, 1);
    static VectorState state;
    memset(&state, 0xAA, sizeof state);
    vector_state_compose(&state, (VectorFeatures){ true, false }, &(VectorParts){ .xmm = xmm });
    static const uint8_t ZEROS[64];
    CHECK(memcmp(state.registers[3], xmm + 3 * 16, 16) == 0);
    CHECK(memcmp(state.registers[3] + 16, ZEROS, 48) == 0);
    CHECK(memcmp(state.registers[20], ZEROS, 64) == 0);
    CHECK(state.masks[0] == 0);
}

static void test_a_thread_that_does_not_exist(void) {
    Arena arena;
    arena_init(&arena, 4096);
    static VectorState state;
    Error error;
    CHECK(!vector_state_read(&arena, 0, &state, &error));
    arena_free(&arena);
}

int main(void) {
    test_avx512_parts();
    test_initial_parts_are_zero();
    test_a_thread_that_does_not_exist();
    return check_exit_code();
}
