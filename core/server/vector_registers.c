/*
 * server/vector_registers.c — see vector_registers.h.
 */
#include "server/vector_registers.h"

#include "base/vector_state.h"
#include "server/protocol.h"

constexpr size_t XMM_SIZE = 16;
constexpr size_t YMM_SIZE = 32;

/* `size` bytes of a register as hex, highest byte first. */
static Str hex_of(Arena *arena, const uint8_t *bytes, size_t size) {
    char *high_first = arena_alloc(arena, size);
    for (size_t i = 0; i < size; i++) {
        high_first[i] = (char)bytes[size - 1 - i];
    }
    return protocol_hex(arena, (Str){ high_first, size });
}

static void add(Value *list, Arena *arena, Str name, Str hex) {
    Value *entry = value_new_object(arena);
    protocol_set_string(entry, arena, "name", name);
    protocol_set_string(entry, arena, "hex", hex);
    value_array_push(list, entry);
}

/* Whether gdb shows another value for the low bits: a frame above the top one is selected, or
   the user changed the register and gdb only writes it when the program goes on. The upper
   bits would belong to another moment. */
static bool is_contradicted(Arena *arena, const Vec *vectors, size_t number, const uint8_t *bytes) {
    for (size_t i = 0; i < vectors->count; i++) {
        const GdbVectorRegister *vector = vec_at(vectors, i);
        if ((size_t)vector->number == number) {
            return !str_equal(vector->hex, hex_of(arena, bytes, XMM_SIZE));
        }
    }
    return false;
}

void vector_registers_to_state(Server *server, Arena *arena, Value *state) {
    Vec vectors = gdb_session_vectors(&server->gdb, arena);
    Value *list = value_new_array(arena);
    for (size_t i = 0; i < vectors.count; i++) {
        const GdbVectorRegister *vector = vec_at(&vectors, i);
        add(list, arena, str_format(arena, "xmm%d", vector->number), vector->hex);
    }
    VectorFeatures features = vector_features();
    Value *wide = value_new_array(arena);
    Value *masks = value_new_array(arena);
    VectorState *registers = arena_alloc(arena, sizeof *registers);
    uint32_t thread_id;
    Error ignored;
    if (features.avx && gdb_session_thread_id(&server->gdb, arena, &thread_id)
        && vector_state_read(arena, thread_id, registers, &ignored)) {
        size_t count = features.avx512 ? VECTOR_COUNT : VECTOR_COUNT / 2;
        size_t size = features.avx512 ? VECTOR_SIZE : YMM_SIZE;
        for (size_t n = 0; n < count; n++) {
            if (!is_contradicted(arena, &vectors, n, registers->registers[n])) {
                add(wide, arena, str_format(arena, "%s%zu", features.avx512 ? "zmm" : "ymm", n),
                    hex_of(arena, registers->registers[n], size));
            }
        }
        for (size_t k = 0; features.avx512 && k < VECTOR_MASK_COUNT; k++) {
            add(masks, arena, str_format(arena, "k%zu", k),
                str_format(arena, "%016llx", (unsigned long long)registers->masks[k]));
        }
    }
    protocol_set(state, "vectors", list);
    protocol_set_bool(state, arena, "avx", features.avx);
    protocol_set_bool(state, arena, "avx512", features.avx512);
    protocol_set(state, "wide_vectors", wide);
    protocol_set(state, "masks", masks);
}
