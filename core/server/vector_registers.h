/*
 * server/vector_registers.h — the vector registers in the state of a stopped program.
 */
#pragma once

#include "server/server.h"

/* Adds to `state`:
     vectors       xmm0-15 as gdb has them: {"name": "xmm9", "hex": 32 digits}
     avx, avx512   what this processor has
     wide_vectors  the whole registers, from Windows: ymm0-15 (64 digits) or, with AVX-512,
                   zmm0-31 (128 digits); empty when they cannot be read
     masks         k0-7 (16 digits), only with AVX-512
   The first digit of every hex is the highest bits. */
void vector_registers_to_state(Server *server, Arena *arena, Value *state);
