/*
 * base/file.c — whole-file reads and writes through the Windows API.
 *
 * The UTF-16 copy of a path is only needed during the call, so functions that do not
 * receive an arena make a small one of their own and free it before returning.
 */
#include "base/file.h"

#include <windows.h>

#include "base/win32.h"

bool file_read_all(Arena *arena, Str path, Str *text, Error *error) {
    HANDLE file = CreateFileW(win32_wide_from_str(arena, path), GENERIC_READ, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        win32_error_from_last(error, "opening %.*s", STR_PRINT(path));
        return false;
    }

    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size)) {
        win32_error_from_last(error, "reading the size of %.*s", STR_PRINT(path));
        CloseHandle(file);
        return false;
    }

    /* ReadFile takes at most 4 GB per call; nothing the core reads comes close. */
    size_t length = (size_t)size.QuadPart;
    char *data = arena_alloc(arena, length);
    DWORD bytes_read = 0;
    bool read_ok = ReadFile(file, data, (DWORD)length, &bytes_read, nullptr);
    if (!read_ok) {
        win32_error_from_last(error, "reading %.*s", STR_PRINT(path));
    }
    CloseHandle(file);
    if (!read_ok) {
        return false;
    }

    *text = (Str){ data, bytes_read };
    return true;
}

bool file_write_all(Str path, Str text, Error *error) {
    Arena scratch;
    arena_init(&scratch, 4096);
    HANDLE file = CreateFileW(win32_wide_from_str(&scratch, path), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    arena_free(&scratch);
    if (file == INVALID_HANDLE_VALUE) {
        win32_error_from_last(error, "creating %.*s", STR_PRINT(path));
        return false;
    }

    DWORD bytes_written = 0;
    bool write_ok = WriteFile(file, text.data, (DWORD)text.length, &bytes_written, nullptr);
    if (!write_ok) {
        win32_error_from_last(error, "writing %.*s", STR_PRINT(path));
    }
    CloseHandle(file);
    return write_ok;
}

bool file_exists(Str path) {
    Arena scratch;
    arena_init(&scratch, 4096);
    DWORD attributes = GetFileAttributesW(win32_wide_from_str(&scratch, path));
    arena_free(&scratch);
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}
