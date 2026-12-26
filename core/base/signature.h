/*
 * base/signature.h — checking who wrote a text (ECDSA P-256 with SHA-256).
 *
 * The license server signs what it answers with a private key only it has; asmdbg carries the
 * public key and can only check. The primitive comes from Windows (BCrypt), like base/sha256.
 */
#pragma once

#include "base/str.h"

constexpr size_t SIGNATURE_KEY_SIZE = 64;       /* the point: X then Y, 32 bytes each, big-endian */
constexpr size_t SIGNATURE_SIZE = 64;           /* r then s, 32 bytes each, big-endian */

/* Whether `signature` was made over `message` by the owner of `public_key`. Wrong sizes and
   points outside the curve are simply not valid. */
bool signature_is_valid(Str public_key, Str message, Str signature);
