/*
 * server/bridge.h — the Python version of the server, for what is not in C yet.
 *
 * The toolchain and new projects (phase C8) are still Python, and so is the conversion of a
 * documentation index installed before the C server (docs_convert, until C7c builds it in C). Until then the C server keeps one `python -m asmdbg serve` running in the
 * background and passes it those requests as they came, getting the answer back. The UI
 * never sees it: it talks to the C server only.
 *
 * The Python and the package are found as the UI found them: ASMDBG_PYTHON and ASMDBG_ROOT
 * when set; otherwise the installed layout (python\ next to the executable) or a clone of
 * the repository above it (with its .venv).
 *
 * TODO(C8): each command moves to C in its phase; the bridge goes away in C8.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/process.h"
#include "base/str.h"
#include "base/thread.h"
#include "base/value.h"

typedef struct {
    Mutex lock;                 /* one request at a time */
    bool is_running;
    Process process;
    Arena arena;                /* the paths found, kept while the server runs */
    Str python;
    Str root;
    int next_id;
} Bridge;

/* Prepares the bridge; Python starts on the first call. */
void bridge_init(Bridge *bridge);

/* Sends `command` with `args` (may be nullptr) and returns the result, parsed into `arena`.
   Fails with the Python server's message, or when Python cannot be started. */
[[nodiscard]] bool bridge_call(Bridge *bridge, Arena *arena, Str command, const Value *args,
                               Value **result, Error *error);

/* Ends the Python server. */
void bridge_close(Bridge *bridge);
