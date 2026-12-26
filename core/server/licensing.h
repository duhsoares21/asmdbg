/*
 * server/licensing.h — the license in the JSON server (license/license).
 *
 * serve asks here before a command that needs the license. A thread of the server talks to the
 * license server, so no request waits for the network, and tells the UI when the state changes:
 * {"event": "license", ...} with what `license_status` answers.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/value.h"
#include "server/server.h"

/* The command `license_status`: {"required": false, "allowed": true} in a build that asks for
   no license, or license_status_value. */
bool licensing_status(Server *server, Arena *arena, const Value *args, Value **result, Error *error);

/* Whether the license allows compiling, debugging, analysing and recording now. */
[[nodiscard]] bool licensing_allows(Arena *arena, Error *error);

/* Starts the thread, when this build asks for a license. It runs until the process ends:
   nothing waits for it, since it may be waiting for the network. */
void licensing_start(Server *server);
