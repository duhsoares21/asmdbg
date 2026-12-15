/*
 * tests/test_thread.c — one thread waking another through a Mutex and a Condition, and the
 * clock measuring the wait.
 */
#include "base/clock.h"
#include "base/thread.h"
#include "tests/check.h"

typedef struct {
    Mutex mutex;
    Condition condition;
    int value;
} Shared;

static void produce(void *argument) {
    Shared *shared = argument;
    clock_sleep(0.05);
    mutex_lock(&shared->mutex);
    shared->value = 42;
    condition_wake_all(&shared->condition);
    mutex_unlock(&shared->mutex);
}

static void test_condition_wakes_the_waiting_thread(void) {
    Shared shared = { 0 };
    mutex_init(&shared.mutex);
    condition_init(&shared.condition);
    double start = clock_seconds();

    Thread producer;
    thread_start(&producer, produce, &shared);
    mutex_lock(&shared.mutex);
    while (shared.value == 0) {
        condition_wait(&shared.condition, &shared.mutex, 5.0);
    }
    mutex_unlock(&shared.mutex);
    thread_join(&producer);

    double elapsed = clock_seconds() - start;
    CHECK(shared.value == 42);
    CHECK(elapsed >= 0.03 && elapsed < 4.0);
}

static void test_local_time_is_plausible(void) {
    ClockTime now = clock_local_time();
    CHECK(now.year >= 2026 && now.month >= 1 && now.month <= 12);
    CHECK(now.weekday >= 0 && now.weekday <= 6);
}

int main(void) {
    test_condition_wakes_the_waiting_thread();
    test_local_time_is_plausible();
    return check_exit_code();
}
