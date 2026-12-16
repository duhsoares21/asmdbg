/*
 * server/serve.h — `asmdbg-core serve`: reading requests, the worker that runs them, and the
 * table of commands. See server/server.h for the protocol.
 */
#pragma once

/* Serves the protocol on standard input and output until "quit" or the end of the input.
   Returns the exit code. */
int serve_run(void);
