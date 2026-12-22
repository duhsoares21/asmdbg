/*
 * tests/test_timeflow_index.c — the index of a recording (timeflow/index.h) gives exactly
 * what timeflow/replay gives, on a small ring filled many times over and indexed densely
 * (many checkpoints and run marks), and on the open run of a recording still in progress.
 */
#include <string.h>

#include "tests/check.h"
#include "timeflow/index.h"
#include "timeflow/replay.h"

enum { SIZE = 64, TICKS = 20000 };

static uint8_t truth[TICKS + 1][SIZE];      /* memory at each tick */

/* A recording of TICKS instructions in runs of up to 7, each writing two small ranges
   (sometimes the same bytes again), in a ring that drops its oldest records many times. */
static void record(TfRecording *recording) {
    uint8_t memory[SIZE] = { 0 };
    tf_recording_init(recording, 0x500, memory, SIZE, TF_JOURNAL_MIN);
    memcpy(truth[0], memory, SIZE);
    uint32_t seed = 777;
    for (uint64_t tick = 0; tick < TICKS; tick++) {
        tf_recording_instruction(recording, 0, 0x10 + tick % 7, tick % 7 != 0);
        for (int n = 0; n < 2; n++) {
            seed = seed * 1103515245u + 12345u;
            size_t address = (seed >> 16) % (SIZE - 4);
            size_t size = 1 + (seed >> 8) % 4;
            uint8_t bytes[4];
            for (size_t i = 0; i < size; i++) {
                bytes[i] = (seed >> 28) == 0 ? memory[address + i] : (uint8_t)(seed >> (i * 3));
            }
            memcpy(memory + address, bytes, size);
            tf_recording_add_write(recording, tick, 0x10 + tick % 7, 0x500 + address,
                                   TF_ORIGIN_PROGRAM, bytes, size);
        }
        memcpy(truth[tick + 1], memory, SIZE);
    }
}

static void test_memory_and_last_write(const TfRecording *recording, const TfIndex *index) {
    uint8_t bytes[SIZE];
    CHECK(!tf_index_memory(index, recording->base_tick - 1, 0x500, SIZE, bytes));
    CHECK(!tf_index_memory(index, recording->now_tick + 1, 0x500, SIZE, bytes));
    CHECK(!tf_index_memory(index, recording->now_tick, 0x4FF, 2, bytes));
    int wrong = 0;
    int wrong_writes = 0;
    for (uint64_t tick = recording->base_tick; tick <= recording->now_tick; tick++) {
        CHECK(tf_index_memory(index, tick, 0x500, SIZE, bytes));
        wrong += memcmp(bytes, truth[tick], SIZE) != 0;
        size_t address = tick % (SIZE - 3);
        CHECK(tf_index_memory(index, tick, 0x500 + address, 3, bytes));
        wrong += memcmp(bytes, truth[tick] + address, 3) != 0;
        TfWrite expected;
        TfWrite got;
        bool has_expected = tf_replay_last_write(recording, tick, 0x500 + address, 2, &expected);
        bool has_got = tf_index_last_write(index, tick, 0x500 + address, 2, &got);
        wrong_writes += has_expected != has_got
                        || (has_got && (got.tick != expected.tick || got.data != expected.data));
    }
    CHECK(wrong == 0);
    CHECK(wrong_writes == 0);
}

static void test_runs(const TfRecording *recording, const TfIndex *index) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    Vec all;
    (void)tf_replay_runs(recording, &arena, 0, UINT64_MAX, 0, &all);
    CHECK(all.count > 50);
    int wrong = 0;
    size_t at = 0;
    for (uint64_t tick = recording->base_tick; tick < recording->now_tick; tick++) {
        while (at < all.count) {
            const TfRun *run = vec_at(&all, at);
            if (run->tick + run->count > tick) {
                break;
            }
            at += 1;
        }
        const TfRun *expected = at < all.count ? vec_at(&all, at) : nullptr;
        bool has_expected = expected != nullptr && expected->tick <= tick;
        TfRun got;
        bool has_got = tf_index_run_at(index, tick, &got);
        wrong += has_expected != has_got
                 || (has_got && memcmp(&got, expected, sizeof got) != 0);
        if (has_got && tick % 37 == 0) {
            Vec near;
            size_t current;
            uint64_t ordinal;
            CHECK(tf_index_runs_near(index, &arena, tick, 3, 4, &near, &current, &ordinal));
            wrong += ordinal != at;
            size_t first = at >= 3 ? at - 3 : 0;
            size_t last = at + 4 < all.count ? at + 4 : all.count - 1;
            wrong += near.count != last - first + 1 || current != at - first;
            for (size_t i = 0; i < near.count && i + first < all.count; i++) {
                wrong += memcmp(vec_at(&near, i), vec_at(&all, first + i), sizeof(TfRun)) != 0;
            }
        }
    }
    CHECK(wrong == 0);
    TfRun run;
    CHECK(!tf_index_run_at(index, recording->now_tick, &run));
    arena_free(&arena);
}

static void test_changes(const TfRecording *recording, const TfIndex *index) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    int wrong = 0;
    for (size_t address = 0; address < SIZE - 2; address += 5) {
        uint64_t from = recording->base_tick + 100 + address;
        uint64_t to = recording->now_tick - 50;
        Vec changes;
        CHECK(!tf_index_changes(index, &arena, 0x500 + address, 2, from, to, 0, &changes));
        size_t next = 0;
        for (uint64_t tick = from; tick < to; tick++) {
            if (memcmp(truth[tick] + address, truth[tick + 1] + address, 2) == 0) {
                continue;
            }
            const TfChange *change = next < changes.count ? vec_at(&changes, next) : nullptr;
            wrong += change == nullptr || change->tick != tick
                     || memcmp(change->bytes, truth[tick + 1] + address, 2) != 0
                     || change->at != 0x10 + tick % 7;
            next += 1;
        }
        wrong += next != changes.count;
        Vec few;
        CHECK(tf_index_changes(index, &arena, 0x500 + address, 2, from, to, 3, &few));
        const TfChange *third = vec_at(&few, 2);
        const TfChange *expected = vec_at(&changes, 2);
        wrong += few.count != 3 || third->tick != expected->tick
                 || memcmp(third->bytes, expected->bytes, 2) != 0;
    }
    CHECK(wrong == 0);
    arena_free(&arena);
}

static void test_densely_indexed_ring(void) {
    static TfRecording recording;
    record(&recording);
    CHECK(recording.dropped_writes > 0 && recording.base_tick > 0);
    TfIndex index = { 0 };
    tf_index_build_with(&index, &recording, 2048, 8);
    CHECK(index.checkpoints.count > 20 && index.run_marks.count > 10);
    CHECK(tf_index_is_current(&index, &recording));
    test_memory_and_last_write(&recording, &index);
    test_runs(&recording, &index);
    test_changes(&recording, &index);

    tf_index_build(&index, &recording);             /* the default spacing: one checkpoint */
    CHECK(index.checkpoints.count == 1);
    test_memory_and_last_write(&recording, &index);
    test_runs(&recording, &index);

    tf_recording_instruction(&recording, 0, 0x10, false);
    CHECK(!tf_index_is_current(&index, &recording));
    tf_index_free(&index);
    tf_recording_free(&recording);
}

/* The open run of a recording in progress, and a value larger than TF_VALUE_MAX. */
static void test_open_run_and_large_value(void) {
    static uint8_t memory[3 * TF_VALUE_MAX];
    TfRecording recording;
    tf_recording_init(&recording, 0, memory, sizeof memory, 0);
    tf_recording_instruction(&recording, 0, 0x10, false);
    tf_recording_instruction(&recording, 0, 0x11, true);
    tf_recording_instruction(&recording, 0, 0x30, false);
    tf_recording_instruction(&recording, 0, 0x31, true);
    static uint8_t big[2 * TF_VALUE_MAX + 5];
    memset(big, 0x5A, sizeof big);
    tf_recording_add_write(&recording, 2, 0x30, 100, TF_ORIGIN_SYSTEM, big, sizeof big);
    TfIndex index = { 0 };
    tf_index_build(&index, &recording);
    TfRun run;
    CHECK(tf_index_run_at(&index, 3, &run) && run.tick == 2 && run.count == 2);
    CHECK(tf_index_run_at(&index, 1, &run) && run.tick == 0 && run.last == 0x11);
    Arena arena;
    arena_init(&arena, 4096);
    Vec near;
    size_t current;
    uint64_t ordinal;
    CHECK(tf_index_runs_near(&index, &arena, 0, 5, 5, &near, &current, &ordinal));
    CHECK(near.count == 2 && current == 0 && ordinal == 0);
    CHECK(tf_index_runs_near(&index, &arena, 3, 5, 5, &near, &current, &ordinal));
    CHECK(near.count == 2 && current == 1 && ordinal == 1);     /* the open run */
    static uint8_t bytes[sizeof memory];
    CHECK(tf_index_memory(&index, 3, 0, sizeof memory, bytes));
    CHECK(bytes[99] == 0 && bytes[100] == 0x5A && bytes[100 + sizeof big - 1] == 0x5A
          && bytes[100 + sizeof big] == 0);
    CHECK(tf_index_memory(&index, 2, 0, sizeof memory, bytes) && bytes[100] == 0);
    arena_free(&arena);
    tf_index_free(&index);
    tf_recording_free(&recording);
}

int main(void) {
    test_densely_indexed_ring();
    test_open_run_and_large_value();
    return check_exit_code();
}
