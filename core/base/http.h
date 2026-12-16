/*
 * base/http.h — downloading a file over HTTP or HTTPS.
 *
 * asmdbg downloads a handful of pinned files (documentation, toolchain) and nothing else, so
 * this is one call: fetch a URL into a file. The bytes are hashed as they are written,
 * because every caller compares the result with a pinned SHA-256. The transfer goes through
 * WinHTTP, which brings the system's TLS, proxy settings and redirects.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"

/* Downloads `url` into the file `path`, created or replaced, and puts the SHA-256 of the
   bytes in `sha256` (64 hex digits in `arena`). Redirects are followed; any final status
   other than 200 is a failure. Each wait for the server gives up after 60 seconds. On
   failure the partial file is deleted, and the message does not repeat the URL. */
[[nodiscard]] bool http_download(Arena *arena, Str url, Str user_agent, Str path, Str *sha256,
                                 Error *error);
