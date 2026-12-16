/*
 * console_host.c — asmdbg-console-host: the program's console that stays open after it ends
 * (Windows). Replaces asmdbg/console_host.py.
 *
 *     asmdbg-console-host run PROGRAM [ARGS...]
 *         Owns the console (started with a console of its own): runs the program in it and
 *         reports on standard output (a pipe to the server) "pid N" when it starts and
 *         "exit N" when it ends, then shows the exit code and waits for a key. Its exit code
 *         is the program's.
 *     asmdbg-console-host attach PID
 *         Joins the console of a program already started (gdb stopped it at main) and
 *         answers "ready" or "fail N"; when the program ends, shows the exit code and waits
 *         for a key. Started without a console of its own.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/arena.h"
#include "base/console.h"
#include "base/process.h"
#include "base/str.h"

/* The message under the program's output; the code shown signed and as 8 hex digits. */
static Str prompt_text(Arena *arena, uint32_t code) {
    return str_format(arena, "\n\n[asmdbg] O programa terminou com código %d (0x%08X). "
                             "Pressione uma tecla para fechar esta janela...",
                      (int32_t)code, code);
}

static void report(const char *format, unsigned long value) {
    printf(format, value);
    fflush(stdout);
}

static int run_program(Arena *arena, int count, char **argv) {
    Str *arguments = arena_alloc(arena, (size_t)count * sizeof(Str) + 1);
    for (int i = 1; i < count; i++) {
        arguments[i - 1] = str_from_cstr(argv[i]);
    }
    ProcessCommand command = { .program = str_from_cstr(argv[0]), .arguments = arguments,
                               .argument_count = (size_t)count - 1 };
    Process process;
    Error error;
    if (!process_start_in_console(&command, &process, &error)) {
        printf("error %s\n", error.message);
        fflush(stdout);
        return 2;
    }
    report("pid %lu\n", process_id(&process));
    int code = 0;
    if (!process_wait(&process, &code, &error)) {
        code = 1;
    }
    process_close(&process);
    report("exit %lu\n", (uint32_t)code);
    console_prompt(prompt_text(arena, (uint32_t)code));
    return code;
}

static int attach(Arena *arena, uint32_t pid) {
    Process process;
    bool is_watched = process_watch_id(pid, &process);
    uint32_t failure = 0;
    if (!console_attach(pid, &failure) || !is_watched) {
        report("fail %lu\n", failure);
        if (is_watched) {
            process_close(&process);
        }
        return 1;
    }
    report("ready\n", 0);
    int code = 0;
    Error error;
    if (!process_wait(&process, &code, &error)) {
        code = 0;
    }
    process_close(&process);
    console_prompt(prompt_text(arena, (uint32_t)code));
    return 0;
}

int main(int argc, char **argv) {
    console_ignore_interrupts();
    Arena arena;
    arena_init(&arena, 16 * 1024);
    int status = 2;
    if (argc >= 3 && strcmp(argv[1], "run") == 0) {
        status = run_program(&arena, argc - 2, argv + 2);
    } else if (argc == 3 && strcmp(argv[1], "attach") == 0) {
        status = attach(&arena, (uint32_t)strtoul(argv[2], nullptr, 10));
    } else {
        fputs("uso: asmdbg-console-host run PROGRAMA [ARGS...] | attach PID\n", stderr);
    }
    arena_free(&arena);
    return status;
}
