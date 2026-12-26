/*
 * base/machine.h — telling this computer from the others, and numbers nobody can guess.
 *
 * A license is tied to a computer. The identifier is the SHA-256 of the MachineGuid Windows
 * creates when it is installed: the same for every user and program, gone after a reinstall,
 * and the hash keeps the GUID itself from leaving the computer.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

/* The identifier, 64 lowercase hex digits in `arena`. */
[[nodiscard]] bool machine_identifier(Arena *arena, Str *identifier, Error *error);

/* `byte_count` random bytes from the system, as lowercase hex in `arena`. */
Str machine_random_hex(Arena *arena, size_t byte_count);
