/*
 * tests/test_timeflow.c — a TimeFlow recording fed by hand: runs opened and extended, the
 * value of memory at any tick, the last write, writes split in pieces, and the ring that
 * drops its oldest records into the base without changing any value it still covers.
 */
#include <string.h>

#include "tests/check.h"
#include "timeflow/recording.h"
#include "timeflow/replay.h"

static int64_t index_by_offset([[maybe_unused]] void *context, const TfRun *run,
                               uint64_t address) {
    return (int64_t)(address - run->start);     /* one-byte instructions */
}

static void test_runs_and_passes(void) {
    uint8_t memory[16] = { 0 };
    TfRecording recording;
    tf_recording_init(&recording, 0x100, memory, sizeof memory, 0);
    CHECK(recording.journal_size == TF_JOURNAL_MIN);
    CHECK(tf_recording_instruction(&recording, 0, 0x10, false) == 0);
    CHECK(tf_recording_instruction(&recording, 0, 0x11, true) == 1);
    CHECK(tf_recording_instruction(&recording, 0, 0x12, true) == 2);
    CHECK(tf_recording_instruction(&recording, 0, 0x10, false) == 3);    /* jumped back */
    CHECK(tf_recording_instruction(&recording, 0, 0x11, true) == 4);
    CHECK(tf_recording_instruction(&recording, 7, 0x12, true) == 5);     /* other segment */

    Arena arena;
    arena_init(&arena, 4096);
    Vec runs;
    CHECK(!tf_replay_runs(&recording, &arena, 0, 100, 0, &runs));
    CHECK(runs.count == 3);
    const TfRun *first = vec_at(&runs, 0);
    const TfRun *second = vec_at(&runs, 1);
    const TfRun *open = vec_at(&runs, 2);
    CHECK(first->tick == 0 && first->count == 3 && first->start == 0x10 && first->last == 0x12);
    CHECK(second->tick == 3 && second->count == 2 && second->last == 0x11);
    CHECK(open->tick == 5 && open->count == 1 && open->segment == 7);
    CHECK(tf_replay_runs(&recording, &arena, 1, 4, 1, &runs) && runs.count == 1);
    CHECK(!tf_replay_runs(&recording, &arena, 3, 5, 0, &runs) && runs.count == 1);

    Vec ticks;
    tf_replay_passes(&recording, &arena, 0x11, index_by_offset, nullptr, &ticks);
    CHECK(ticks.count == 2 && *(uint64_t *)vec_at(&ticks, 0) == 1
          && *(uint64_t *)vec_at(&ticks, 1) == 4);
    arena_free(&arena);
    tf_recording_free(&recording);
}

static void test_values_and_last_write(void) {
    uint8_t memory[16];
    for (int i = 0; i < 16; i++) {
        memory[i] = (uint8_t)i;
    }
    TfRecording recording;
    tf_recording_init(&recording, 0x100, memory, sizeof memory, 0);
    for (uint64_t tick = 0; tick < 4; tick++) {
        tf_recording_instruction(&recording, 0, 0x10 + tick, true);
    }
    tf_recording_add_write(&recording, 1, 0x11, 0x104, TF_ORIGIN_PROGRAM,
                           (const uint8_t *)"\xAA\xBB", 2);
    tf_recording_add_write(&recording, 2, 0x12, 0x105, TF_ORIGIN_SYSTEM,
                           (const uint8_t *)"\xCC", 1);

    uint8_t bytes[4];
    CHECK(tf_replay_value(&recording, 1, 0x103, 4, bytes));          /* before tick 1 runs */
    CHECK(memcmp(bytes, "\x03\x04\x05\x06", 4) == 0);
    CHECK(tf_replay_value(&recording, 2, 0x103, 4, bytes));
    CHECK(memcmp(bytes, "\x03\xAA\xBB\x06", 4) == 0);
    CHECK(tf_replay_value(&recording, 4, 0x103, 4, bytes));
    CHECK(memcmp(bytes, "\x03\xAA\xCC\x06", 4) == 0);
    CHECK(!tf_replay_value(&recording, 5, 0x103, 4, bytes));          /* the future */
    CHECK(!tf_replay_value(&recording, 1, 0x10E, 4, bytes));          /* outside memory */

    TfWrite write;
    CHECK(tf_replay_last_write(&recording, 4, 0x105, 1, &write));
    CHECK(write.tick == 2 && write.at == 0x12 && write.size == 1);
    CHECK(write.origin == TF_ORIGIN_SYSTEM);
    CHECK(tf_replay_last_write(&recording, 2, 0x105, 1, &write) && write.tick == 1);
    CHECK(write.address == 0x104 && write.size == 2 && write.origin == TF_ORIGIN_PROGRAM);
    uint8_t written[2];
    tf_recording_read(&recording, write.data, written, 2);
    CHECK(written[0] == 0xAA && written[1] == 0xBB);
    CHECK(!tf_replay_last_write(&recording, 1, 0x105, 1, &write));
    CHECK(!tf_replay_last_write(&recording, 4, 0x100, 4, &write));

    Arena arena;
    arena_init(&arena, 4096);
    Vec writes;
    CHECK(!tf_replay_writes(&recording, &arena, 2, 4, 0, &writes) && writes.count == 1);

    tf_recording_patch_base(&recording, 0x100, (const uint8_t *)"\x77", 1);
    CHECK(tf_replay_value(&recording, 0, 0x100, 1, bytes) && bytes[0] == 0x77);
    arena_free(&arena);
    tf_recording_free(&recording);
}

/* A small ring is filled many times over: what it still covers must keep the values a full
   copy of memory had at each tick. */
static void test_ring_drops_into_the_base(void) {
    enum { SIZE = 64, TICKS = 20000 };
    static uint8_t truth[TICKS + 1][SIZE];      /* memory at each tick */
    uint8_t memory[SIZE] = { 0 };
    TfRecording recording;
    tf_recording_init(&recording, 0, memory, SIZE, TF_JOURNAL_MIN);
    memcpy(truth[0], memory, SIZE);
    uint32_t seed = 12345;
    for (uint64_t tick = 0; tick < TICKS; tick++) {
        tf_recording_instruction(&recording, 0, tick % 7, tick % 7 != 0);
        for (int n = 0; n < 2; n++) {
            seed = seed * 1103515245u + 12345u;
            size_t address = (seed >> 16) % (SIZE - 4);
            size_t size = 1 + (seed >> 8) % 4;
            uint8_t bytes[4];
            for (size_t i = 0; i < size; i++) {
                bytes[i] = (uint8_t)(seed >> (i * 3));
            }
            memcpy(memory + address, bytes, size);
            tf_recording_add_write(&recording, tick, tick, address, TF_ORIGIN_PROGRAM, bytes,
                                   size);
        }
        memcpy(truth[tick + 1], memory, SIZE);
    }
    CHECK(recording.dropped_writes > 0 && recording.dropped_runs > 0);
    CHECK(recording.base_tick > 0 && recording.base_tick < TICKS);
    CHECK(tf_recording_used(&recording) <= recording.journal_size);
    uint8_t bytes[SIZE];
    CHECK(!tf_replay_value(&recording, recording.base_tick - 1, 0, SIZE, bytes));
    int wrong = 0;
    for (uint64_t tick = recording.base_tick; tick <= TICKS; tick += 97) {
        CHECK(tf_replay_value(&recording, tick, 0, SIZE, bytes));
        wrong += memcmp(bytes, truth[tick], SIZE) != 0;
    }
    CHECK(tf_replay_value(&recording, TICKS, 0, SIZE, bytes) && memcmp(bytes, memory, SIZE) == 0);
    CHECK(wrong == 0);
    tf_recording_free(&recording);
}

static void test_large_write_in_pieces(void) {
    static uint8_t memory[100000];
    static uint8_t big[100000];
    for (size_t i = 0; i < sizeof big; i++) {
        big[i] = (uint8_t)(i * 7);
    }
    TfRecording recording;
    tf_recording_init(&recording, 0, memory, sizeof memory, TF_JOURNAL_MIN);
    tf_recording_instruction(&recording, 0, 0, false);
    tf_recording_add_write(&recording, 0, 0, 0, TF_ORIGIN_SYSTEM, big, sizeof big);
    CHECK(recording.write_count + recording.dropped_writes > 1);
    uint8_t bytes[TF_VALUE_MAX];
    int wrong = 0;
    for (size_t at = 0; at + TF_VALUE_MAX <= sizeof big; at += TF_VALUE_MAX) {
        CHECK(tf_replay_value(&recording, 1, at, TF_VALUE_MAX, bytes));
        wrong += memcmp(bytes, big + at, TF_VALUE_MAX) != 0;
    }
    CHECK(wrong == 0);
    tf_recording_free(&recording);
}

int main(void) {
    test_runs_and_passes();
    test_values_and_last_write();
    test_ring_drops_into_the_base();
    test_large_write_in_pieces();
    return check_exit_code();
}
