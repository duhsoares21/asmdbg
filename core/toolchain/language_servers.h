/*
 * toolchain/language_servers.h — the language servers asmdbg downloads for the Editor Mode.
 *
 * A language server is a separate program that knows one language; the UI talks to it (the
 * core only installs it). Those that come as a program that runs by itself are here; those
 * that a package manager installs are in toolchain/server_installers. The ones here are
 * packages like the build tools (toolchain/packages: pinned URL and SHA-256, same installation), in a folder of
 * their own: ASMDBG_SERVERS_DIR when set, otherwise servers in asmdbg's folder
 * (base/app_folder).
 */
#pragma once

#include "base/json.h"
#include "toolchain/packages.h"

extern const ToolchainPackage LANGUAGE_SERVERS[];
extern const size_t LANGUAGE_SERVER_COUNT;

Str language_servers_folder(Arena *arena);

/* What `asmdbg servers list --json` prints: for each server its key, title, version, size of
   the download, license, and the path of the program, null when it is not installed; then the
   rows of server_installers_status. */
Value *language_servers_status(Arena *arena);
