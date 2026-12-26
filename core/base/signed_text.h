/*
 * base/signed_text.h — the signed texts asmdbg takes from the network: "PAYLOAD.SIGNATURE".
 *
 * Both parts are base64url without padding. The signature (base/signature) covers the
 * characters of PAYLOAD as they are written, so nothing depends on how what is inside is
 * formatted. The license (license/token) and the update (update/update) use it, each with a
 * key of its own.
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"

/* Puts in `payload` the decoded text, in `arena`; false when the owner of `public_key` did not
   sign it. */
[[nodiscard]] bool signed_text_read(Arena *arena, Str text, Str public_key, Str *payload);

/* The bytes of a key written in lowercase hex digits. */
Str signed_text_key(Arena *arena, Str hex);
