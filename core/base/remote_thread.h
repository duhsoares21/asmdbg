/*
 * base/remote_thread.h — a thread of another process, stopped for a moment to read its
 * thread-local slots.
 *
 * The TimeFlow recorder inside an instrumented x86-64 program keeps its record pointer in a
 * TLS slot of the program's main thread (timeflow/x64_layout.h). When the program has to
 * be stopped without passing its frame marker (phase FX4b1), asmdbg suspends that thread,
 * reads the slot from the thread's TEB (NtQueryInformationThread gives the TEB address,
 * ReadProcessMemory the slot) and only then ends the process, so what was recorded up to
 * the last complete record is kept.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base/error.h"

typedef struct {
    void *thread;               /* HANDLE */
    void *process;              /* HANDLE, for reading its memory */
    uint64_t teb;               /* address of the thread's TEB in its process */
} RemoteThread;

/* Opens thread `thread_id` of process `process_id` and suspends it (x86-64 processes). */
[[nodiscard]] bool remote_thread_suspend(uint32_t process_id, uint32_t thread_id,
                                         RemoteThread *thread, Error *error);

/* The value of TLS slot `slot` (0-63, TlsGetValue's index) of the suspended thread. */
[[nodiscard]] bool remote_thread_tls_slot(const RemoteThread *thread, unsigned slot,
                                          uint64_t *value, Error *error);

/* Lets the thread go on and closes the handles. */
void remote_thread_resume(RemoteThread *thread);

/* Copies `size` bytes at `address` of process `process_id` (phase FX4b2: the real memory of
   a recording program at a pause, to compare with what its recording rebuilds). */
[[nodiscard]] bool remote_memory_read(uint32_t process_id, uint64_t address, void *buffer,
                                      size_t size, Error *error);
