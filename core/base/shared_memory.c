/*
 * base/shared_memory.c — see shared_memory.h.
 */
#include "base/shared_memory.h"

#include <string.h>

#include <windows.h>

bool shared_memory_open(Str name, SharedMemory *memory, Error *error) {
    memset(memory, 0, sizeof *memory);
    wchar_t wide[256];
    int length = MultiByteToWideChar(CP_UTF8, 0, name.data, (int)name.length, wide, 255);
    if (length <= 0) {
        error_set(error, "nome de memoria compartilhada invalido");
        return false;
    }
    wide[length] = 0;
    HANDLE handle = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, wide);
    if (handle == nullptr) {
        error_set(error, "memoria compartilhada %.*s nao existe", STR_PRINT(name));
        return false;
    }
    void *view = MapViewOfFile(handle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0);
    if (view == nullptr) {
        CloseHandle(handle);
        error_set(error, "nao foi possivel mapear %.*s", STR_PRINT(name));
        return false;
    }
    MEMORY_BASIC_INFORMATION info;
    size_t size = VirtualQuery(view, &info, sizeof info) != 0 ? info.RegionSize : 0;
    *memory = (SharedMemory){ .handle = handle, .view = view, .size = size };
    return true;
}

void shared_memory_close(SharedMemory *memory) {
    if (memory->view != nullptr) {
        UnmapViewOfFile(memory->view);
    }
    if (memory->handle != nullptr) {
        CloseHandle(memory->handle);
    }
    memset(memory, 0, sizeof *memory);
}
