/*
 * base/thread.c — Mutex, Condition and Thread on the Windows API.
 *
 * SRWLOCK and CONDITION_VARIABLE are a single pointer, so the header can hold them as a
 * `void *` without including <windows.h>; the static_asserts check that assumption.
 */
#include "base/thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

static_assert(sizeof(SRWLOCK) == sizeof(void *));
static_assert(sizeof(CONDITION_VARIABLE) == sizeof(void *));

void mutex_init(Mutex *mutex) {
    InitializeSRWLock((PSRWLOCK)&mutex->state);
}

void mutex_lock(Mutex *mutex) {
    AcquireSRWLockExclusive((PSRWLOCK)&mutex->state);
}

void mutex_unlock(Mutex *mutex) {
    ReleaseSRWLockExclusive((PSRWLOCK)&mutex->state);
}

void condition_init(Condition *condition) {
    InitializeConditionVariable((PCONDITION_VARIABLE)&condition->state);
}

void condition_wait(Condition *condition, Mutex *mutex, double timeout_seconds) {
    DWORD milliseconds = timeout_seconds <= 0 ? 0 : (DWORD)(timeout_seconds * 1000.0 + 0.5);
    SleepConditionVariableSRW((PCONDITION_VARIABLE)&condition->state, (PSRWLOCK)&mutex->state,
                              milliseconds, 0);
}

void condition_wake_all(Condition *condition) {
    WakeAllConditionVariable((PCONDITION_VARIABLE)&condition->state);
}

static DWORD WINAPI run_thread(void *parameter) {
    Thread *thread = parameter;
    thread->function(thread->argument);
    return 0;
}

void thread_start(Thread *thread, void (*function)(void *argument), void *argument) {
    thread->function = function;
    thread->argument = argument;
    thread->handle = CreateThread(nullptr, 0, run_thread, thread, 0, nullptr);
    if (thread->handle == nullptr) {
        fputs("asmdbg-core: could not start a thread\n", stderr);
        abort();
    }
}

void thread_cancel_io(Thread *thread) {
    CancelSynchronousIo(thread->handle);
}

void thread_join(Thread *thread) {
    WaitForSingleObject(thread->handle, INFINITE);
    CloseHandle(thread->handle);
    thread->handle = nullptr;
}
