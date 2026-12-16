/*
 * server/documentation.h — the commands of the Docs tab: docs_status, docs_search, docs_page
 * and docs_lookup, and the catalog completion reads (functions, macros and types of the
 * libraries).
 *
 * The index (docs/index) is loaded on the first request and kept, and loaded again when
 * docs.index changes on disk: the UI's install button runs `asmdbg docs build`, which writes
 * a new one while the server runs. A documentation installed by asmdbg 0.4 and older has only
 * the Python version's docs.sqlite: it counts as not installed, and the install button
 * builds docs.index from the downloads already there.
 */
#pragma once

#include "base/arena.h"
#include "base/error.h"
#include "base/value.h"
#include "server/server.h"

bool documentation_status(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error);
bool documentation_search(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error);
bool documentation_page(Server *server, Arena *arena, const Value *args, Value **result,
                        Error *error);
bool documentation_lookup(Server *server, Arena *arena, const Value *args, Value **result,
                          Error *error);

/* The pages completion offers, as [library, title, kind, signature] rows in `arena`;
   nullptr when the documentation is not installed. */
Value *documentation_catalog_rows(Server *server, Arena *arena);
