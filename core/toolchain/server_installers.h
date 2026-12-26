/*
 * toolchain/server_installers.h — the language servers that come from a package manager.
 *
 * Servers written in JavaScript are installed by the npm of asmdbg's own Node.js, the `node`
 * package of LANGUAGE_SERVERS, into its folder: the .cmd that npm creates there finds the
 * node.exe beside it, and the user's own npm packages are left alone. The C# and the Go
 * server are installed by the SDK, which they also need to work, into a folder of their own.
 * The version of each server is pinned; the package manager checks what it downloads.
 */
#pragma once

#include "base/error.h"
#include "base/json.h"

typedef struct ServerInstaller ServerInstaller;

/* The server called `key`; nullptr when no package manager installs it. */
const ServerInstaller *server_installer_find(Str key);

/* Adds to `rows` what `asmdbg servers list --json` prints for these servers: the fields of
   language_servers_status, plus "manager" (npm, dotnet, go) and "needs" and "needs_url" (the SDK and its page) when the SDK
   that installs the server is missing. `root` is the folder of the servers. */
void server_installers_status(Arena *arena, Str root, Value *rows);

/* Whether installing it takes the `node` package, which the caller installs first. */
bool server_installer_uses_node(const ServerInstaller *server);

/* Runs the package manager. What it printed goes to `output`, also when it fails. */
[[nodiscard]] bool server_installer_run(Arena *arena, const ServerInstaller *server, Str root,
                                        Str *output, Error *error);

/* Whether the pinned version is installed. */
bool server_installer_is_installed(Arena *arena, const ServerInstaller *server, Str root);

/* "pyright 1.1.414", for the progress lines. */
Str server_installer_title(Arena *arena, const ServerInstaller *server);
