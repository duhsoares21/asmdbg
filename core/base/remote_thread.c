/*
 * base/remote_thread.c — see remote_thread.h.
 */
#include "base/remote_thread.h"

#include <windows.h>

/* TEB.TlsSlots of an x86-64 thread (64 pointers). */
constexpr uint64_t TEB_TLS_SLOTS = 0x1480;
constexpr unsigned TLS_SLOTS = 64;

/* THREAD_BASIC_INFORMATION of NtQueryInformationThread (winternl.h does not declare it). */
typedef struct {
    LONG exit_status;
    PVOID teb;
    struct {
        HANDLE process;
        HANDLE thread;
    } client;
    ULONG_PTR affinity;
    LONG priority;
    LONG base_priority;
} ThreadBasic;

typedef LONG(NTAPI *QueryThread)(HANDLE thread, ULONG what, PVOID buffer, ULONG length,
                                  PULONG returned);

static bool thread_teb(HANDLE thread, uint64_t *teb) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    QueryThread query = ntdll == nullptr
                            ? nullptr
                            : (QueryThread)(void (*)(void))GetProcAddress(
                                  ntdll, "NtQueryInformationThread");
    ThreadBasic basic = { 0 };
    if (query == nullptr || query(thread, 0, &basic, sizeof basic, nullptr) < 0) {
        return false;
    }
    *teb = (uint64_t)(uintptr_t)basic.teb;
    return *teb != 0;
}

bool remote_thread_suspend(uint32_t process_id, uint32_t thread_id, RemoteThread *thread,
                           Error *error) {
    *thread = (RemoteThread){ 0 };
    HANDLE process = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE,
                                 process_id);
    HANDLE handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE,
                               thread_id);
    uint64_t teb = 0;
    if (process == nullptr || handle == nullptr || !thread_teb(handle, &teb)
        || SuspendThread(handle) == (DWORD)-1) {
        error_set(error, "nao consegui parar a thread %u do processo %u (erro %lu)",
                  thread_id, process_id, GetLastError());
        if (handle != nullptr) {
            CloseHandle(handle);
        }
        if (process != nullptr) {
            CloseHandle(process);
        }
        return false;
    }
    thread->thread = handle;
    thread->process = process;
    thread->teb = teb;
    return true;
}

bool remote_thread_tls_slot(const RemoteThread *thread, unsigned slot, uint64_t *value,
                            Error *error) {
    uint64_t address = thread->teb + TEB_TLS_SLOTS + 8 * (uint64_t)slot;
    SIZE_T done = 0;
    if (slot >= TLS_SLOTS
        || !ReadProcessMemory(thread->process, (LPCVOID)(uintptr_t)address, value,
                              sizeof *value, &done)
        || done != sizeof *value) {
        error_set(error, "nao consegui ler o slot %u da thread (erro %lu)", slot,
                  GetLastError());
        return false;
    }
    return true;
}

void remote_thread_resume(RemoteThread *thread) {
    if (thread->thread != nullptr) {
        (void)ResumeThread(thread->thread);
        CloseHandle(thread->thread);
    }
    if (thread->process != nullptr) {
        CloseHandle(thread->process);
    }
    *thread = (RemoteThread){ 0 };
}

bool remote_memory_read(uint32_t process_id, uint64_t address, void *buffer, size_t size,
                        Error *error) {
    HANDLE process = OpenProcess(PROCESS_VM_READ, FALSE, process_id);
    SIZE_T read = 0;
    bool is_read = process != nullptr
                   && ReadProcessMemory(process, (LPCVOID)(uintptr_t)address, buffer, size, &read)
                   && read == size;
    if (!is_read) {
        error_set(error, "nao consegui ler %zu bytes em 0x%llx do processo %u (erro %lu)", size,
                  (unsigned long long)address, process_id, GetLastError());
    }
    if (process != nullptr) {
        CloseHandle(process);
    }
    return is_read;
}
