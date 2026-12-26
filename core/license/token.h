/*
 * license/token.h — the signed text the license server answers with, and what it says.
 *
 * A token is "PAYLOAD.SIGNATURE", both in base64url without padding. The payload is a JSON
 * object; the signature (base/signature) covers the characters of PAYLOAD as they are written,
 * so nothing depends on how JSON is formatted. The fields are described in
 * docs/licenca/API.md. A token that is not signed by the server does not exist for the rest of
 * the module: license_token_read is the only way in.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

typedef enum : uint8_t {
    LICENSE_TOKEN_TRIAL,
    LICENSE_TOKEN_LICENSE,
} LicenseTokenKind;

typedef struct {
    LicenseTokenKind kind;
    Str machine;                /* base/machine's identifier, or "*": any computer */
    Str nonce;                  /* the one of the question; empty in a file sent to a customer */
    Str key;                    /* license only */
    int64_t major;              /* license only: the last major version it covers */
    int64_t issued;             /* seconds since 1970, by the server's clock, as the next ones */
    int64_t check_by;           /* license only: when the purchase must have been confirmed
                                   again; 0: never (the license itself has no end) */
    int64_t expires;            /* trial only */
} LicenseToken;

/* Checks the signature of `text` with `public_key` (base/signature's 64 bytes) and reads it;
   the strings live in `arena`. */
[[nodiscard]] bool license_token_read(Arena *arena, Str text, Str public_key, LicenseToken *token,
                                      Error *error);
