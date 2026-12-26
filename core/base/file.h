/*
 * base/file.h — reading and writing whole files.
 *
 * The core reads sources, listings and configuration in one go and works on the text in
 * memory; nothing it handles is large enough to need streaming. Paths are UTF-8, so names
 * with accents or other non-ASCII characters work.
 */
#pragma once

#include <stdint.h>

#include "base/arena.h"
#include "base/error.h"
#include "base/str.h"
#include "base/vec.h"

/* Reads the whole file into memory taken from `arena`; the text lives as long as the arena.
   The bytes are returned as they are, with no newline or encoding conversion. */
[[nodiscard]] bool file_read_all(Arena *arena, Str path, Str *text, Error *error);

/* Creates the file, or replaces its contents, with exactly the bytes of `text`. */
[[nodiscard]] bool file_write_all(Str path, Str text, Error *error);

/* Whether `path` names an existing file (not a directory). */
bool file_exists(Str path);

/* The absolute form of `path`, with "." and ".." resolved; a relative path starts at the
   process's current folder. The file need not exist. */
Str file_full_path(Arena *arena, Str path);

/* Whether `path` is absolute: "C:\..." or "\\server\..." (either slash). */
bool file_is_absolute(Str path);

/* The last part of `path`, after its last slash: "main.asm" of "C:\src\main.asm". */
Str file_name_of(Str path);

/* The folder of `path`, without a final slash (Python's Path.parent): "C:\src" of
   "C:\src\main.asm"; a drive's root keeps its slash, "C:\". Empty when `path` has no
   folder part. */
Str file_folder_of(Str path);

/* `name` inside `folder`: `name` itself when it is absolute, otherwise the two joined with
   a backslash. Nothing is resolved; file_full_path does that. */
Str file_join(Arena *arena, Str folder, Str name);

/* Whether two paths name the same file as Windows sees it: case and slash do not matter.
   Nothing is resolved: "a\\..\\b" and "b" differ. */
bool file_same_path(Str a, Str b);

/* `path` as seen from the folder `start`, both made absolute first: "src\\main.asm",
   "..\\shared\\x.inc", or "." for the folder itself. Case is ignored when comparing the
   parts, as Windows does, but the parts that remain keep the case of `path`. On another
   drive there is no relative form, and the absolute path comes back. */
Str file_relative_path(Arena *arena, Str path, Str start);

/* What tells one version of a file from the next: its last write time and size. A build
   that writes the file again changes it. */
typedef struct {
    uint64_t write_time;        /* in 100 ns units, as Windows keeps it */
    uint64_t size;
} FileStamp;

/* The stamp of the file at `path`; false when it does not exist. */
bool file_stamp(Str path, FileStamp *stamp);

/* Whether `path` names an existing folder. */
bool file_is_folder(Str path);

/* Creates the folder `path`; its parent must exist. A folder that already exists is fine. */
[[nodiscard]] bool file_make_folder(Str path, Error *error);

/* Creates the folder `path` and every missing folder above it (Python's mkdir(parents=True)). */
[[nodiscard]] bool file_make_folders(Str path, Error *error);

/* Deletes the folder `path` with everything inside it (Python's shutil.rmtree), read-only
   files included. A link to a folder (junction, symbolic link) is deleted without touching
   the folder it points to. Paths inside it may be longer than 260 characters. A folder that
   does not exist is fine. */
[[nodiscard]] bool file_remove_tree(Str path, Error *error);

/* Whether another process holds the file open without letting others open it: a program
   that is running, for its executable. False when the file does not exist. */
bool file_is_in_use(Str path);

/* The short (8.3) form Windows keeps for an existing path, such as "C:\\MEUSPR~1\\x.rc";
   empty when the file does not exist or the volume keeps no short names. Tools that split
   paths at spaces (windres) receive this form. */
Str file_short_path(Arena *arena, Str path);

/* Renames `from` to `to`, replacing `to` if it exists: how a finished download takes the
   place of the old file in one step. */
[[nodiscard]] bool file_replace(Str from, Str to, Error *error);

typedef struct {
    Str name;                   /* the name alone, without the folder */
    bool is_folder;
} FileEntry;

/* The files and folders directly inside `folder` ("." and ".." left out), in the order the
   file system gives them. A folder that does not exist, or cannot be read, has no entries. */
Vec file_list_folder(Arena *arena, Str folder);                     /* FileEntry */

/*
 * Open files, for programs that read and write as they go (the DOS file functions of the
 * emulator). These report only whether a call worked, and for opening and deleting, which
 * of the three reasons DOS distinguishes made it fail: the emulated program receives that as
 * a DOS error code, so there is no message to build.
 */
typedef enum : uint8_t {
    FILE_OPEN_READ,             /* must exist */
    FILE_OPEN_READ_WRITE,       /* must exist */
    FILE_OPEN_CREATE,           /* created, or emptied if it exists; read and write */
} FileOpenMode;

typedef enum : uint8_t {
    FILE_PROBLEM_NOT_FOUND,
    FILE_PROBLEM_PATH_NOT_FOUND,    /* a folder in the path does not exist */
    FILE_PROBLEM_DENIED,            /* anything else: in use, read-only, a folder... */
} FileProblem;

typedef enum : uint8_t {
    FILE_SEEK_FROM_START,
    FILE_SEEK_FROM_CURRENT,
    FILE_SEEK_FROM_END,
} FileSeekOrigin;

typedef struct {
    void *handle;
} FileHandle;

[[nodiscard]] bool file_open(Str path, FileOpenMode mode, FileHandle *file, FileProblem *problem);

/* Reads up to `size` bytes; fewer (down to 0) at the end of the file. */
[[nodiscard]] bool file_read(FileHandle file, void *buffer, size_t size, size_t *bytes_read);
[[nodiscard]] bool file_write(FileHandle file, const void *data, size_t size);

/* Moves the position; fails if it would become negative. Returns the new position. */
[[nodiscard]] bool file_seek(FileHandle file, int64_t offset, FileSeekOrigin origin,
                             uint64_t *position);

/* Cuts the file at the current position. */
[[nodiscard]] bool file_truncate(FileHandle file);

void file_close(FileHandle file);

[[nodiscard]] bool file_delete(Str path, FileProblem *problem);

/* ------------------------------------------------------------------ temporary folders */

/* Creates a new, empty folder inside the system's temporary folder, for files that a tool
   writes and asmdbg reads back (a listing, a map). Its path goes to `path`. */
[[nodiscard]] bool file_make_temp_folder(Arena *arena, Str *path, Error *error);

/* Deletes the files directly inside `path`, then the folder. Subfolders are not entered: a
   temporary folder of file_make_temp_folder has none. Failures are ignored, as with a
   temporary file left behind. */
void file_remove_temp_folder(Str path);
