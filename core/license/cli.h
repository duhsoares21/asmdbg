/*
 * license/cli.h — `asmdbg license`, for the command line and for the UI's license window.
 *
 *     asmdbg license status [--json]
 *     asmdbg license activate KEY [--json]
 *     asmdbg license refresh [--json]
 *     asmdbg license deactivate [--json]
 *     asmdbg license import FILE [--json]
 *
 * The UI runs these as separate processes because they wait for the network, while its server
 * may be busy with the program being debugged. With --json the answer is one object:
 * {"ok", "error", "status"}, the status being license_status_value's.
 */
#pragma once

/* Runs `license ...`; argv[2] is the subcommand. Returns 0 when it worked (`status`: when the
   license allows the work), 1 when it did not, -1 when the arguments are wrong. */
int license_cli(int argc, char **argv);
