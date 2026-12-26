/*
 * license/store.h — license.json: what asmdbg remembers about its license between runs.
 *
 * Only the token is protected, by its signature. The other fields are plain: they are worth
 * at most the first three days without a connection.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

typedef struct {
    Str token;                  /* the server's last signed answer; empty: none */
    Str key;                    /* typed and not activated yet, or the one refused */
    bool is_key_waiting;        /* `key` still has to be activated */
    bool is_refused;            /* the server stopped accepting `key` on this computer */
    int64_t first_run;
    int64_t last_seen;          /* the latest time seen: a clock set back does not go below it */
    int64_t last_try;           /* the last question to the server */
    Str problem;                /* why it failed; empty: it did not */
} LicenseStore;

/* Reads the file; a missing or unreadable one gives an empty store. */
LicenseStore license_store_load(Arena *arena, Str folder);

/* Replaces the file in one step, creating the folder. */
[[nodiscard]] bool license_store_save(Arena *arena, Str folder, const LicenseStore *store,
                                      Error *error);
