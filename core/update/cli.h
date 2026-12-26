/*
 * update/cli.h — the command `asmdbg update`, for the terminal and for the UI.
 *
 *     asmdbg update status|check|download|install [--json]
 *     asmdbg update check --daily [--json]      only when it is time to (what the UI does alone)
 *
 * With --json the last line is {"ok", "error", "status"}; before it, `download` prints its
 * progress. The UI runs it as a process of its own: it waits for the network.
 */
#pragma once

/* Runs the command; the exit code, or -1 when the arguments are wrong. */
int update_cli(int argc, char **argv);
