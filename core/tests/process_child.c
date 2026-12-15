/*
 * tests/process_child.c — a program for test_process to start.
 *
 * The first argument picks what it does, so one executable can check every side of
 * base/process: how arguments arrive, the working directory, the environment, exit codes,
 * both output streams and standard input. Arguments are read with CommandLineToArgvW, the
 * same splitting a normal Windows program gets, and printed as UTF-8, one per line.
 */
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <shellapi.h>

static void print_wide(const wchar_t *text) {
    char utf8[8192];
    int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof utf8, nullptr, nullptr);
    fwrite(utf8, 1, (size_t)(length - 1), stdout);
    fputc('\n', stdout);
}

/* Writes `count` bytes to each stream, alternating, to fill both pipes past their buffers. */
static void write_both_streams(int count) {
    char block[1024];
    memset(block, 'o', sizeof block);
    for (int written = 0; written < count; written += (int)sizeof block) {
        fwrite(block, 1, sizeof block, stdout);
        fwrite(block, 1, sizeof block, stderr);
    }
}

int main(void) {
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
    int count = 0;
    wchar_t **arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (count < 2) {
        return 100;
    }
    const wchar_t *mode = arguments[1];

    if (wcscmp(mode, L"args") == 0) {
        for (int i = 2; i < count; i++) {
            print_wide(arguments[i]);
        }
    } else if (wcscmp(mode, L"cwd") == 0) {
        wchar_t directory[MAX_PATH];
        GetCurrentDirectoryW(MAX_PATH, directory);
        print_wide(directory);
    } else if (wcscmp(mode, L"env") == 0 && count == 3) {
        wchar_t value[1024];
        bool found = GetEnvironmentVariableW(arguments[2], value, 1024) > 0;
        print_wide(found ? value : L"<unset>");
    } else if (wcscmp(mode, L"exit") == 0 && count == 3) {
        return _wtoi(arguments[2]);
    } else if (wcscmp(mode, L"stderr") == 0) {
        fputs("to stdout", stdout);
        fputs("to stderr", stderr);
    } else if (wcscmp(mode, L"both") == 0 && count == 3) {
        write_both_streams(_wtoi(arguments[2]));
    } else if (wcscmp(mode, L"cat") == 0) {
        int c;
        while ((c = getchar()) != EOF) {
            putchar(c);
            if (c == '\n') {
                fflush(stdout);
            }
        }
    } else if (wcscmp(mode, L"sleep") == 0 && count == 3) {
        Sleep((DWORD)_wtoi(arguments[2]));
    } else {
        return 101;
    }
    return 0;
}
