/*
 * main.c — entry point of asmdbg-core.
 *
 * For now it only answers --version, which is enough to prove the build works. Each later
 * phase adds its command here and hands the work to its module; this file stays a thin
 * dispatcher and is the only place allowed to call exit() or print usage.
 */
#include <stdio.h>
#include <string.h>

static void print_usage(void) {
    fprintf(stderr, "usage: asmdbg-core --version\n");
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("asmdbg-core %s\n", ASMDBG_CORE_VERSION);
        return 0;
    }

    print_usage();
    return 2;
}
