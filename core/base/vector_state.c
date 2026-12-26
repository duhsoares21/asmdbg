/*
 * base/vector_state.c — see vector_state.h.
 */
#include "base/vector_state.h"

#include <string.h>
#include <windows.h>

constexpr DWORD STATE_FLAGS = CONTEXT_ALL | CONTEXT_XSTATE;
constexpr size_t LOW_COUNT = 16;            /* the registers that exist without AVX-512 */

VectorFeatures vector_features(void) {
    DWORD64 enabled = GetEnabledXStateFeatures();
    bool avx = (enabled & XSTATE_MASK_AVX) != 0;
    return (VectorFeatures){
        .avx = avx,
        .avx512 = avx && (enabled & XSTATE_MASK_AVX512) == XSTATE_MASK_AVX512,
    };
}

void vector_state_compose(VectorState *state, VectorFeatures features, const VectorParts *parts) {
    memset(state, 0, sizeof *state);
    state->features = features;
    for (size_t n = 0; n < LOW_COUNT; n++) {
        if (parts->xmm != nullptr) {
            memcpy(state->registers[n], parts->xmm + 16 * n, 16);
        }
        if (parts->ymm_high != nullptr) {
            memcpy(state->registers[n] + 16, parts->ymm_high + 16 * n, 16);
        }
        if (parts->zmm_high != nullptr) {
            memcpy(state->registers[n] + 32, parts->zmm_high + 32 * n, 32);
        }
        if (parts->zmm_upper != nullptr) {
            memcpy(state->registers[LOW_COUNT + n], parts->zmm_upper + VECTOR_SIZE * n, VECTOR_SIZE);
        }
    }
    if (parts->masks != nullptr) {
        memcpy(state->masks, parts->masks, sizeof state->masks);
    }
}

/* One part of the state Windows answered with, or nullptr when it is in its initial state. */
static const uint8_t *part_of(CONTEXT *context, DWORD64 present, DWORD feature) {
    return (present & (1ULL << feature)) != 0 ? LocateXStateFeature(context, feature, nullptr)
                                              : nullptr;
}

static bool failed(Error *error, const char *what, uint32_t thread_id) {
    error_set(error, "%s falhou para a thread %u (erro %lu)", what, thread_id, GetLastError());
    return false;
}

bool vector_state_read(Arena *arena, uint32_t thread_id, VectorState *state, Error *error) {
    /* Not SetXStateFeaturesMask's answer: it accepts features the processor does not have. */
    VectorFeatures features = vector_features();
    if (!features.avx) {
        error_set(error, "esta CPU nao tem AVX, ou o Windows nao o habilitou");
        return false;
    }
    DWORD size = 0;
    (void)InitializeContext(nullptr, STATE_FLAGS, nullptr, &size);
    if (size == 0) {
        return failed(error, "InitializeContext", thread_id);
    }
    void *buffer = arena_alloc(arena, size);
    CONTEXT *context = nullptr;
    if (!InitializeContext(buffer, STATE_FLAGS, &context, &size)) {
        return failed(error, "InitializeContext", thread_id);
    }
    DWORD64 wanted = XSTATE_MASK_AVX | (features.avx512 ? XSTATE_MASK_AVX512 : 0);
    if (!SetXStateFeaturesMask(context, wanted)) {
        return failed(error, "SetXStateFeaturesMask", thread_id);
    }
    HANDLE thread = OpenThread(THREAD_GET_CONTEXT, FALSE, thread_id);
    if (thread == nullptr) {
        return failed(error, "OpenThread", thread_id);
    }
    bool is_read = GetThreadContext(thread, context);
    if (!is_read) {
        (void)failed(error, "GetThreadContext", thread_id);
    }
    CloseHandle(thread);
    DWORD64 present = 0;
    if (!is_read || !GetXStateFeaturesMask(context, &present)) {
        return is_read ? failed(error, "GetXStateFeaturesMask", thread_id) : false;
    }
    VectorParts parts = {
        .xmm = LocateXStateFeature(context, XSTATE_LEGACY_SSE, nullptr),
        .ymm_high = part_of(context, present, XSTATE_AVX),
        .masks = part_of(context, present, XSTATE_AVX512_KMASK),
        .zmm_high = part_of(context, present, XSTATE_AVX512_ZMM_H),
        .zmm_upper = part_of(context, present, XSTATE_AVX512_ZMM),
    };
    vector_state_compose(state, features, &parts);
    return true;
}
