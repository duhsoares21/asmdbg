/*
 * base/shared_memory.h — memory another process shares by name (a named file mapping).
 *
 * The TimeFlow recorder inside an instrumented program writes its records into a mapping
 * named after the program's process (timeflow/x64_layout.h); asmdbg opens it by that name and
 * reads it while the program waits at the frame marker, or after it ended, without a
 * debugger. The view stays valid (and keeps the memory alive) until shared_memory_close, even
 * after the program has exited.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/error.h"
#include "base/str.h"

typedef struct {
    void *handle;
    uint8_t *view;
    size_t size;
} SharedMemory;

/* Opens the mapping called `name` for reading and writing; false when there is none. */
[[nodiscard]] bool shared_memory_open(Str name, SharedMemory *memory, Error *error);

void shared_memory_close(SharedMemory *memory);
