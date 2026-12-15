/*
 * base/thread.h — threads, and the locks that let them share data.
 *
 * The emulated DOS machine runs on one thread while another delivers keys and asks it to
 * pause; the JSON server (phase C6) works the same way. Mutex and Condition wrap the
 * Windows slim reader/writer lock and condition variable: both are one pointer in size, need
 * no cleanup and can be zero-initialized, so they live inside the structures they protect.
 */
#pragma once

typedef struct {
    void *state;
} Mutex;

typedef struct {
    void *state;
} Condition;

/* Owned by whoever starts the thread; it must stay where it is until thread_join. */
typedef struct {
    void (*function)(void *argument);
    void *argument;
    void *handle;
} Thread;

/* Both start unlocked/unsignalled; a zero-filled Mutex or Condition is also ready to use. */
void mutex_init(Mutex *mutex);
void mutex_lock(Mutex *mutex);
void mutex_unlock(Mutex *mutex);

void condition_init(Condition *condition);

/* Releases `mutex`, waits until woken or until `timeout_seconds` pass, and takes `mutex`
   back. Wake-ups can be spurious: callers check their condition in a loop. */
void condition_wait(Condition *condition, Mutex *mutex, double timeout_seconds);
void condition_wake_all(Condition *condition);

/* Runs `function(argument)` on a new thread described by `thread`. Starting a thread only
   fails when the system is out of resources, which aborts like running out of memory does. */
void thread_start(Thread *thread, void (*function)(void *argument), void *argument);

/* Makes a blocking read or write the thread is doing now return with a failure (a pipe
   kept open by another process would otherwise block it for good). Does nothing when the
   thread is not blocked. */
void thread_cancel_io(Thread *thread);

/* Waits for the thread to end and releases it. */
void thread_join(Thread *thread);
