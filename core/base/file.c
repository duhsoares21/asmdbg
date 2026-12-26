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

Str file_full_path(Arena *arena, Str path) {
    const wchar_t *wide = win32_wide_from_str(arena, path);
    DWORD needed = GetFullPathNameW(wide, 0, nullptr, nullptr);
    if (needed == 0) {
        return str_copy(arena, path);
    }
    wchar_t *full = arena_alloc(arena, needed * sizeof(wchar_t));
    if (GetFullPathNameW(wide, needed, full, nullptr) == 0) {
        return str_copy(arena, path);
    }
    return win32_str_from_wide(arena, full);
}

bool file_is_absolute(Str path) {
    return (path.length >= 3 && path.data[1] == ':'
            && (path.data[2] == '\\' || path.data[2] == '/'))
           || (path.length >= 2 && (path.data[0] == '\\' || path.data[0] == '/')
               && (path.data[1] == '\\' || path.data[1] == '/'));
}

Str file_name_of(Str path) {
    size_t start = path.length;
    while (start > 0 && path.data[start - 1] != '\\' && path.data[start - 1] != '/') {
        start -= 1;
    }
    return str_slice(path, start, path.length);
}

Str file_folder_of(Str path) {
    size_t end = path.length - file_name_of(path).length;
    while (end > 0 && (path.data[end - 1] == '\\' || path.data[end - 1] == '/')) {
        end -= 1;
    }
    if (end == 2 && path.data[1] == ':' && path.length > 2) {
        end = 3;                        /* "C:\" */
    }
    return str_slice(path, 0, end);
}

Str file_join(Arena *arena, Str folder, Str name) {
    if (file_is_absolute(name) || folder.length == 0) {
        return name;
    }
    char last = folder.data[folder.length - 1];
    const char *separator = last == '\\' || last == '/' ? "" : "\\";
    return str_format(arena, "%.*s%s%.*s", STR_PRINT(folder), separator, STR_PRINT(name));
}

static char fold_path_char(char c) {
    if (c == '/') {
        return '\\';
    }
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

bool file_same_path(Str a, Str b) {
    if (a.length != b.length) {
        return false;
    }
    for (size_t i = 0; i < a.length; i++) {
        if (fold_path_char(a.data[i]) != fold_path_char(b.data[i])) {
            return false;
        }
    }
    return true;
}

/* The length of the drive part of an absolute path: "C:" or "\\server\share". */
static size_t drive_length(Str path) {
    if (path.length >= 2 && path.data[1] == ':') {
        return 2;
    }
    size_t separators = 0;
    size_t at = 0;
    while (at < path.length) {
        if (path.data[at] == '\\' || path.data[at] == '/') {
            separators += 1;
            if (separators == 4) {
                break;
            }
        }
        at += 1;
    }
    return at;
}

/* The parts of the path after the drive, split at the slashes (empty parts skipped). */
static Vec path_parts(Arena *arena, Str path) {
    Vec parts;
    vec_init(&parts, arena, sizeof(Str));
    size_t start = drive_length(path);
    for (size_t at = start; at <= path.length; at++) {
        if (at == path.length || path.data[at] == '\\' || path.data[at] == '/') {
            if (at > start) {
                *(Str *)vec_push(&parts) = str_slice(path, start, at);
            }
            start = at + 1;
        }
    }
    return parts;
}

Str file_relative_path(Arena *arena, Str path, Str start) {
    Str full = file_full_path(arena, path);
    Str base = file_full_path(arena, start);
    Str full_drive = str_slice(full, 0, drive_length(full));
    if (!file_same_path(full_drive, str_slice(base, 0, drive_length(base)))) {
        return full;
    }

    Vec path_list = path_parts(arena, full);
    Vec start_list = path_parts(arena, base);
    size_t common = 0;
    while (common < path_list.count && common < start_list.count
           && file_same_path(*(Str *)vec_at(&path_list, common),
                             *(Str *)vec_at(&start_list, common))) {
        common += 1;
    }

    StrBuilder builder;
    str_builder_init(&builder, arena);
    for (size_t i = common; i < start_list.count; i++) {
        str_builder_append(&builder, builder.length > 0 ? STR_LIT("\\..") : STR_LIT(".."));
    }
    for (size_t i = common; i < path_list.count; i++) {
        if (builder.length > 0) {
            str_builder_append_char(&builder, '\\');
        }
        str_builder_append(&builder, *(Str *)vec_at(&path_list, i));
    }
    return builder.length > 0 ? str_builder_result(&builder) : STR_LIT(".");
}

bool file_stamp(Str path, FileStamp *stamp) {
    Arena scratch;
    arena_init(&scratch, 4096);
    WIN32_FILE_ATTRIBUTE_DATA data;
    bool found = GetFileAttributesExW(win32_wide_from_str(&scratch, path), GetFileExInfoStandard,
                                      &data) != 0
                 && (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    arena_free(&scratch);
    if (found) {
        stamp->write_time = (uint64_t)data.ftLastWriteTime.dwHighDateTime << 32
                            | data.ftLastWriteTime.dwLowDateTime;
        stamp->size = (uint64_t)data.nFileSizeHigh << 32 | data.nFileSizeLow;
    }
    return found;
}

bool file_is_folder(Str path) {
    Arena scratch;
    arena_init(&scratch, 4096);
    DWORD attributes = GetFileAttributesW(win32_wide_from_str(&scratch, path));
    arena_free(&scratch);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool file_make_folder(Str path, Error *error) {
    Arena scratch;
    arena_init(&scratch, 4096);
    bool ok = CreateDirectoryW(win32_wide_from_str(&scratch, path), nullptr)
              || GetLastError() == ERROR_ALREADY_EXISTS;
    if (!ok) {
        win32_error_from_last(error, "creating %.*s", STR_PRINT(path));
    }
    arena_free(&scratch);
    return ok;
}

bool file_make_folders(Str path, Error *error) {
    if (file_is_folder(path)) {
        return true;
    }
    Str parent = file_folder_of(path);
    if (parent.length > 0 && parent.length < path.length && !file_make_folders(parent, error)) {
        return false;
    }
    return file_make_folder(path, error);
}

bool file_replace(Str from, Str to, Error *error) {
    Arena scratch;
    arena_init(&scratch, 4096);
    bool ok = MoveFileExW(win32_wide_from_str(&scratch, from), win32_wide_from_str(&scratch, to),
                          MOVEFILE_REPLACE_EXISTING);
    if (!ok) {
        win32_error_from_last(error, "replacing %.*s", STR_PRINT(to));
    }
    arena_free(&scratch);
    return ok;
}

/* Whether the folder is a link to another one: a junction or a symbolic link. */
static bool is_folder_link(Arena *arena, Str path) {
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(win32_wide_from_str(arena, path), &found);
    if (search == INVALID_HANDLE_VALUE) {
        return false;
    }
    FindClose(search);
    return (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0
           && IsReparseTagNameSurrogate(found.dwReserved0);
}

static bool remove_tree(Str path, Error *error) {
    if (!file_is_folder(path)) {
        return true;
    }
    Arena scratch;
    arena_init(&scratch, 4096);
    Vec entries;
    if (is_folder_link(&scratch, path)) {
        vec_init(&entries, &scratch, sizeof(FileEntry));    /* only the link goes */
    } else {
        entries = file_list_folder(&scratch, path);
    }
    bool ok = true;
    for (size_t i = 0; i < entries.count && ok; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        Str inside = file_join(&scratch, path, entry->name);
        wchar_t *wide = win32_wide_from_str(&scratch, inside);
        if (entry->is_folder) {
            ok = remove_tree(inside, error);
        } else if (!SetFileAttributesW(wide, FILE_ATTRIBUTE_NORMAL) || !DeleteFileW(wide)) {
            win32_error_from_last(error, "deleting %.*s", STR_PRINT(inside));
            ok = false;
        }
    }
    if (ok && !RemoveDirectoryW(win32_wide_from_str(&scratch, path))) {
        win32_error_from_last(error, "deleting %.*s", STR_PRINT(path));
        ok = false;
    }
    arena_free(&scratch);
    return ok;
}

bool file_remove_tree(Str path, Error *error) {
    Arena scratch;
    arena_init(&scratch, 1024);
    /* npm's folders go past the 260 characters of a normal path */
    Str full = file_full_path(&scratch, path);
    if (full.length > 1 && full.data[1] == ':') {
        full = str_format(&scratch, "\\\\?\\%.*s", STR_PRINT(full));
    }
    bool ok = remove_tree(full, error);
    arena_free(&scratch);
    return ok;
}

bool file_is_in_use(Str path) {
    Arena scratch;
    arena_init(&scratch, 1024);
    HANDLE file = CreateFileW(win32_wide_from_str(&scratch, path), GENERIC_READ, 0, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool is_in_use = file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION;
    if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
    }
    arena_free(&scratch);
    return is_in_use;
}

Str file_short_path(Arena *arena, Str path) {
    wchar_t buffer[MAX_PATH * 4];
    DWORD length = GetShortPathNameW(win32_wide_from_str(arena, path), buffer,
                                     sizeof buffer / sizeof buffer[0]);
    if (length == 0 || length >= sizeof buffer / sizeof buffer[0]) {
        return (Str){ 0 };
    }
    return win32_str_from_wide(arena, buffer);
}

Vec file_list_folder(Arena *arena, Str folder) {
    Vec entries;
    vec_init(&entries, arena, sizeof(FileEntry));
    Str pattern = file_join(arena, folder, STR_LIT("*"));
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(win32_wide_from_str(arena, pattern), &found);
    if (search == INVALID_HANDLE_VALUE) {
        return entries;
    }
    do {
        Str name = win32_str_from_wide(arena, found.cFileName);
        if (str_equal(name, STR_LIT(".")) || str_equal(name, STR_LIT(".."))) {
            continue;
        }
        FileEntry *entry = vec_push(&entries);
        entry->name = name;
        entry->is_folder = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    } while (FindNextFileW(search, &found));
    FindClose(search);
    return entries;
}

static FileProblem problem_from_last_error(void) {
    switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND:
        return FILE_PROBLEM_NOT_FOUND;
    case ERROR_PATH_NOT_FOUND:
        return FILE_PROBLEM_PATH_NOT_FOUND;
    default:
        return FILE_PROBLEM_DENIED;
    }
}

bool file_open(Str path, FileOpenMode mode, FileHandle *file, FileProblem *problem) {
    DWORD access = mode == FILE_OPEN_READ ? GENERIC_READ : GENERIC_READ | GENERIC_WRITE;
    DWORD disposition = mode == FILE_OPEN_CREATE ? CREATE_ALWAYS : OPEN_EXISTING;
    Arena scratch;
    arena_init(&scratch, 4096);
    HANDLE handle = CreateFileW(win32_wide_from_str(&scratch, path), access,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, disposition,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        *problem = problem_from_last_error();
    }
    arena_free(&scratch);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    file->handle = handle;
    return true;
}

bool file_read(FileHandle file, void *buffer, size_t size, size_t *bytes_read) {
    DWORD count = 0;
    bool ok = ReadFile(file.handle, buffer, (DWORD)size, &count, nullptr);
    *bytes_read = count;
    return ok;
}

bool file_write(FileHandle file, const void *data, size_t size) {
    DWORD count = 0;
    return WriteFile(file.handle, data, (DWORD)size, &count, nullptr) && count == size;
}

bool file_seek(FileHandle file, int64_t offset, FileSeekOrigin origin, uint64_t *position) {
    static const DWORD methods[] = { FILE_BEGIN, FILE_CURRENT, FILE_END };
    LARGE_INTEGER distance = { .QuadPart = offset };
    LARGE_INTEGER new_position;
    if (!SetFilePointerEx(file.handle, distance, &new_position, methods[origin])) {
        return false;
    }
    *position = (uint64_t)new_position.QuadPart;
    return true;
}

bool file_truncate(FileHandle file) {
    return SetEndOfFile(file.handle);
}

void file_close(FileHandle file) {
    CloseHandle(file.handle);
}

bool file_delete(Str path, FileProblem *problem) {
    Arena scratch;
    arena_init(&scratch, 4096);
    bool ok = DeleteFileW(win32_wide_from_str(&scratch, path));
    if (!ok) {
        *problem = problem_from_last_error();
    }
    arena_free(&scratch);
    return ok;
}

/* ------------------------------------------------------------------ temporary folders */

bool file_make_temp_folder(Arena *arena, Str *path, Error *error) {
    wchar_t temp[MAX_PATH + 1];
    DWORD length = GetTempPathW(MAX_PATH + 1, temp);
    if (length == 0 || length > MAX_PATH) {
        win32_error_from_last(error, "temporary folder");
        return false;
    }
    Str base = win32_str_from_wide(arena, temp);
    /* The process id and a counter keep names unique inside this process and among
       several asmdbg processes; a folder left by an earlier run is skipped. */
    static _Atomic uint32_t counter;
    for (int attempt = 0; attempt < 100; attempt++) {
        uint32_t number = counter++;
        Str folder = str_format(arena, "%.*sasmdbg-%lu-%lu", STR_PRINT(base),
                                (unsigned long)GetCurrentProcessId(), (unsigned long)number);
        if (CreateDirectoryW(win32_wide_from_str(arena, folder), nullptr)) {
            *path = folder;
            return true;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) {
            win32_error_from_last(error, "creating %.*s", STR_PRINT(folder));
            return false;
        }
    }
    error_set(error, "creating a temporary folder in %.*s: every name is taken", STR_PRINT(base));
    return false;
}

void file_remove_temp_folder(Str path) {
    Arena scratch;
    arena_init(&scratch, 4096);
    Str pattern = str_format(&scratch, "%.*s\\*", STR_PRINT(path));
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(win32_wide_from_str(&scratch, pattern), &found);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                Str name = win32_str_from_wide(&scratch, found.cFileName);
                Str file = str_format(&scratch, "%.*s\\%.*s", STR_PRINT(path), STR_PRINT(name));
                DeleteFileW(win32_wide_from_str(&scratch, file));
            }
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
    RemoveDirectoryW(win32_wide_from_str(&scratch, path));
    arena_free(&scratch);
}
