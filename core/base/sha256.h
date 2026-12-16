/*
 * base/sha256.h — SHA-256 of bytes that arrive in pieces.
 *
 * Every file asmdbg downloads (documentation, toolchain) is pinned by its SHA-256, and the
 * download is hashed as it is written, so the bytes are read only once. The hash itself comes
 * from Windows (BCrypt): it is a primitive the system already ships and keeps correct.
 */
#pragma once

#include <stddef.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

typedef struct {
    void *algorithm;            /* BCRYPT_ALG_HANDLE */
    void *hash;                 /* BCRYPT_HASH_HANDLE */
} Sha256;

/* Starts a new hash. On success the caller must end it with sha256_finish. */
[[nodiscard]] bool sha256_begin(Sha256 *sha, Error *error);

void sha256_update(Sha256 *sha, const void *bytes, size_t size);

/* Ends the hash and releases it; the digest goes to `hex` as 64 lowercase hex digits
   taken from `arena`, the form the pinned values are written in. */
Str sha256_finish(Sha256 *sha, Arena *arena);

/* The digest of a whole file, read in pieces. */
[[nodiscard]] bool sha256_file(Arena *arena, Str path, Str *hex, Error *error);
