/*
 * base/vector_state.h — the whole vector registers of a stopped thread, from Windows.
 *
 * gdb 18 shows only the 128 bits of the xmm registers on Windows, so asmdbg asks Windows for
 * the thread's extended state (XSTATE): the upper half of ymm0-15 and, with AVX-512, the
 * upper half of zmm0-15, the whole zmm16-31 and the masks k0-7. How it was measured, and
 * what was not, is in docs/avx/MEDICAO.md.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"

constexpr size_t VECTOR_COUNT = 32;
constexpr size_t VECTOR_SIZE = 64;          /* bytes of a zmm register */
constexpr size_t VECTOR_MASK_COUNT = 8;

/* What the processor has and Windows saves for every thread. */
typedef struct {
    bool avx;
    bool avx512;                /* all three parts: masks, upper halves and zmm16-31 */
} VectorFeatures;

typedef struct {
    VectorFeatures features;
    /* Byte 0 = bits 7-0. Without AVX-512 only registers 0-15 count, up to byte 31. */
    uint8_t registers[VECTOR_COUNT][VECTOR_SIZE];
    uint64_t masks[VECTOR_MASK_COUNT];
} VectorState;

/* The parts of an extended state, as the processor saves them; nullptr for a part in its
   initial state, whose registers are zero. */
typedef struct {
    const uint8_t *xmm;         /* 16 x 16 bytes: bits 127-0 of registers 0-15 */
    const uint8_t *ymm_high;    /* 16 x 16 bytes: bits 255-128 of registers 0-15 */
    const uint8_t *masks;       /* 8 x 8 bytes */
    const uint8_t *zmm_high;    /* 16 x 32 bytes: bits 511-256 of registers 0-15 */
    const uint8_t *zmm_upper;   /* 16 x 64 bytes: registers 16-31 */
} VectorParts;

VectorFeatures vector_features(void);

/* Puts the parts together. */
void vector_state_compose(VectorState *state, VectorFeatures features, const VectorParts *parts);

/* The registers of thread `thread_id` of any process, which must be stopped (a debugger holds
   it). Fails without AVX, when there is nothing beyond the xmm registers. */
[[nodiscard]] bool vector_state_read(Arena *arena, uint32_t thread_id, VectorState *state,
                                     Error *error);
