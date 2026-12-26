/*
 * base/http.h — downloading a file, and asking a service for a short text, over HTTP or HTTPS.
 *
 * asmdbg downloads a handful of pinned files (documentation, toolchain): one call fetches a
 * URL into a file, hashing the bytes as they are written, because every caller compares the
 * result with a pinned SHA-256. The others are questions to the license server and to the
 * place of the updates. All go through WinHTTP, which brings the system's TLS, proxy settings and redirects.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

/* Told after each piece of a download arrives: the bytes so far, and the size the server
   announced (0 when it did not say). */
typedef void HttpProgress(void *context, uint64_t done, uint64_t total);

/* Downloads `url` into the file `path`, created or replaced, and puts the SHA-256 of the
   bytes in `sha256` (64 hex digits in `arena`). Redirects are followed; any final status
   other than 200 is a failure. Each wait for the server gives up after 60 seconds. On
   failure the partial file is deleted, and the message does not repeat the URL. `progress`
   may be nullptr. */
[[nodiscard]] bool http_download(Arena *arena, Str url, Str user_agent, Str path, Str *sha256,
                                 HttpProgress *progress, void *context, Error *error);

/* Sends `body` (JSON) by POST and reads the answer, whatever its status, into `arena`. Fails
   when no answer comes: no connection, or a wait longer than `timeout_ms`. An answer longer
   than 256 KB is a failure too. */
[[nodiscard]] bool http_post_json(Arena *arena, Str url, Str user_agent, Str body, int timeout_ms,
                                  int *status, Str *answer, Error *error);

/* The same for a short text read by GET. */
[[nodiscard]] bool http_get(Arena *arena, Str url, Str user_agent, int timeout_ms, int *status,
                            Str *answer, Error *error);
