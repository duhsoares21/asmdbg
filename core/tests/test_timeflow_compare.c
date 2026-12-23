/*
 * tests/test_timeflow_compare.c — A x B of a recording (timeflow/compare.h) and the
 * alignment under it (timeflow/align.h).
 *
 * The alignment keeps every item of both sequences once and in order, puts only equal keys
 * in one column, and finds the inserted items as one-sided columns. The comparison runs on a
 * small recording made by hand (one byte per instruction) where each variable stands for one
 * rule: a value inherited from before the stretch and used as an index is reported; one that
 * nobody uses as index, address or condition, one the stretch wrote before reading, and one
 * read by an instruction that also writes it are not. The divergent index then sends a write
 * to another element of a table in B (the moved write).
 */
#include <string.h>

#include "tests/check.h"
#include "timeflow/align.h"
#include "timeflow/compare.h"

/* ------------------------------------------------------------------ alignment */

static bool columns_are_valid(const Vec *columns, const uint64_t *a, size_t a_count,
                              const uint64_t *b, size_t b_count) {
    int64_t next_a = 0;
    int64_t next_b = 0;
    for (size_t c = 0; c < columns->count; c++) {
        const TfAlignColumn *column = vec_at(columns, c);
        if (column->a < 0 && column->b < 0) {
            return false;
        }
        if (column->a >= 0 && column->a != next_a++) {
            return false;
        }
        if (column->b >= 0 && column->b != next_b++) {
            return false;
        }
        if (column->a >= 0 && column->b >= 0 && a[column->a] != b[column->b]) {
            return false;
        }
    }
    return next_a == (int64_t)a_count && next_b == (int64_t)b_count;
}

static size_t one_sided(const Vec *columns, int side) {
    size_t count = 0;
    for (size_t c = 0; c < columns->count; c++) {
        const TfAlignColumn *column = vec_at(columns, c);
        count += side == 0 ? column->b < 0 : column->a < 0;
    }
    return count;
}

static void test_align(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    Vec columns;
    uint64_t same[] = { 1, 2, 3, 2, 3, 4 };
    tf_align(&arena, same, 6, same, 6, &columns);
    CHECK(columns.count == 6 && one_sided(&columns, 0) == 0 && one_sided(&columns, 1) == 0);

    /* a loop body that only A ran: 5 6 between 2 and 3 */
    uint64_t a[] = { 1, 2, 5, 6, 2, 3, 4, 7, 8, 9 };
    uint64_t b[] = { 1, 2, 3, 4, 7, 8, 9 };
    tf_align(&arena, a, 10, b, 7, &columns);
    CHECK(columns_are_valid(&columns, a, 10, b, 7));
    CHECK(one_sided(&columns, 0) == 3 && one_sided(&columns, 1) == 0);
    const TfAlignColumn *third = vec_at(&columns, 2);
    CHECK(third->a == 2 && third->b == -1);

    tf_align(&arena, b, 7, a, 10, &columns);
    CHECK(columns_are_valid(&columns, b, 7, a, 10) && one_sided(&columns, 1) == 3);

    tf_align(&arena, a, 0, b, 7, &columns);
    CHECK(columns.count == 7 && one_sided(&columns, 1) == 7);
    tf_align(&arena, a, 10, b, 0, &columns);
    CHECK(columns.count == 10 && one_sided(&columns, 0) == 10);

    /* nothing in common near: one-sided pairs, everything kept */
    uint64_t x[] = { 10, 11, 12 };
    uint64_t y[] = { 20, 21 };
    tf_align(&arena, x, 3, y, 2, &columns);
    CHECK(columns_are_valid(&columns, x, 3, y, 2) && columns.count == 5);

    /* random edits of random sequences: always valid, and a lone insertion is found */
    enum { LENGTH = 400 };
    uint64_t base[LENGTH];
    uint64_t edited[LENGTH + 40];
    uint32_t seed = 12345;
    int invalid = 0;
    int missed = 0;
    for (int round = 0; round < 300; round++) {
        for (size_t i = 0; i < LENGTH; i++) {
            seed = seed * 1103515245u + 12345u;
            base[i] = (seed >> 16) % 50;
        }
        size_t count = 0;
        for (size_t i = 0; i < LENGTH; i++) {
            seed = seed * 1103515245u + 12345u;
            int edit = (int)((seed >> 16) % 100);
            if (edit == 0 && count < LENGTH + 39) {
                edited[count++] = 100 + (seed >> 8) % 7;    /* inserted */
            }
            if (edit != 1) {
                edited[count++] = base[i];                  /* else deleted */
            }
        }
        tf_align(&arena, base, LENGTH, edited, count, &columns);
        invalid += !columns_are_valid(&columns, base, LENGTH, edited, count);

        memcpy(edited, base, sizeof base);
        size_t at = (size_t)(seed % LENGTH);
        memmove(edited + at + 3, edited + at, (LENGTH - at) * sizeof *edited);
        edited[at] = 900;
        edited[at + 1] = 901;
        edited[at + 2] = 902;
        tf_align(&arena, base, LENGTH, edited, LENGTH + 3, &columns);
        invalid += !columns_are_valid(&columns, base, LENGTH, edited, LENGTH + 3);
        missed += one_sided(&columns, 1) != 3 || one_sided(&columns, 0) != 0;
    }
    CHECK(invalid == 0);
    CHECK(missed == 0);
    arena_free(&arena);
}

/* ------------------------------------------------------------------ comparison */

enum { MEMORY = 0x500, V_HARM = 0x500, V_PLAIN = 0x502, V_WRITTEN = 0x504, V_RMW = 0x506,
       V_TABLE = 0x508 };

/* One byte per instruction; a block ends after 0x17 (a conditional jump). */
static void decode(void *context, const TfRun *run, Arena *arena, Vec *instructions) {
    (void)context;
    vec_init(instructions, arena, sizeof(TfInstruction));
    for (uint64_t address = run->start; address <= run->last; address++) {
        TfInstruction *instruction = vec_push(instructions);
        instruction->address = address;
        instruction->ends_block = address == 0x17;
    }
}

static int64_t index_in_run(void *context, const TfRun *run, uint64_t address) {
    (void)context;
    return address >= run->start && address <= run->last ? (int64_t)(address - run->start)
                                                         : -1;
}

static void put(TfRecording *recording, uint64_t tick, uint64_t at, uint64_t address,
                uint16_t value) {
    uint8_t bytes[2] = { (uint8_t)value, (uint8_t)(value >> 8) };
    tf_recording_add_write(recording, tick, at, address, TF_ORIGIN_PROGRAM, bytes, 2);
}

/* Instructions from..to (inclusive) in one run; writes of the stretch where noted (0x12
   writes the table element `element`, the index being v_harm). */
static void execute(TfRecording *recording, uint64_t from, uint64_t to, uint16_t written,
                    uint16_t rmw, uint64_t element) {
    for (uint64_t address = from; address <= to; address++) {
        uint64_t tick = tf_recording_instruction(recording, 0, address, address != from);
        if (address == 0x10) {
            put(recording, tick, address, V_WRITTEN, written);
        }
        if (address == 0x12) {
            put(recording, tick, address, V_TABLE + 2 * element, 3);
        }
        if (address == 0x15) {
            put(recording, tick, address, V_RMW, rmw);
        }
    }
}

static void test_compare(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfInfo info;
    tf_info_init(&info, &arena);
    uint32_t source = tf_info_add_source(&info, STR_LIT("C:/p/main.asm"), STR_LIT("..."));
    for (uint64_t address = 0x10; address < 0x40; address++) {
        tf_info_add_line(&info, address, 1, source, (int32_t)address, STR_LIT("x"));
    }
    tf_info_add_symbol(&info, STR_LIT("f"), 0x10, 1);
    tf_info_add_symbol(&info, STR_LIT("f.body"), 0x18, 1);
    tf_info_add_symbol(&info, STR_LIT("g"), 0x30, 1);
    tf_info_add_symbol(&info, STR_LIT("v_harm"), V_HARM, 2);
    tf_info_add_symbol(&info, STR_LIT("v_plain"), V_PLAIN, 2);
    tf_info_add_symbol(&info, STR_LIT("v_written"), V_WRITTEN, 2);
    tf_info_add_symbol(&info, STR_LIT("v_rmw"), V_RMW, 2);
    tf_info_add_symbol(&info, STR_LIT("v_table"), V_TABLE, 4);
    tf_info_add_fact(&info, 0x11, STR_LIT("v_harm"), TF_FACT_READ);
    tf_info_add_fact(&info, 0x12, STR_LIT("v_harm"), TF_FACT_INDEX);
    tf_info_add_fact(&info, 0x13, STR_LIT("v_plain"), TF_FACT_READ);
    tf_info_add_fact(&info, 0x14, STR_LIT("v_written"), TF_FACT_READ | TF_FACT_CONDITION);
    tf_info_add_fact(&info, 0x15, STR_LIT("v_rmw"), TF_FACT_READ | TF_FACT_WRITE);
    tf_info_add_fact(&info, 0x16, STR_LIT("v_rmw"), TF_FACT_READ | TF_FACT_CONDITION);
    tf_info_finish(&info);

    uint8_t memory[64] = { 0 };
    memory[V_RMW - MEMORY] = 5;
    TfRecording recording;
    tf_recording_init(&recording, MEMORY, memory, sizeof memory, TF_JOURNAL_MIN);
    execute(&recording, 0x10, 0x1B, 1, 6, 0);           /* A: ticks 0-11, body 0x18-0x19 */
    uint64_t tick = tf_recording_instruction(&recording, 0, 0x30, false);   /* tick 12 */
    put(&recording, tick, 0x30, V_HARM, 1);
    put(&recording, tick, 0x30, V_PLAIN, 7);
    put(&recording, tick, 0x30, V_RMW, 9);
    execute(&recording, 0x10, 0x17, 2, 10, 1);          /* B: ticks 13-20, the jump taken */
    execute(&recording, 0x1A, 0x1B, 0, 0, 0);           /* ticks 21-22 */
    (void)tf_recording_instruction(&recording, 0, 0x30, false);
    tf_recording_close_run(&recording);

    TfMachine machine = { .index_in_run = index_in_run, .decode = decode };
    TfCompare compare = { 0 };
    tf_compare_build(&compare, &recording, &info, &machine, (TfSpan){ 0, 12 },
                     (TfSpan){ 13, 23 });
    CHECK(tf_compare_is_current(&compare, &recording));
    CHECK(compare.side[0].steps.count == 3 && compare.side[1].steps.count == 2);
    CHECK(compare.columns.count == 3);

    CHECK(compare.only.count == 1);
    if (compare.only.count == 1) {
        const TfOnly *only = vec_at(&compare.only, 0);
        CHECK(only->side == TF_SIDE_A && only->start == 0x18 && only->last == 0x19);
        CHECK(only->from == 8 && only->to == 10);
    }

    CHECK(compare.divergences.count == 1);
    if (compare.divergences.count == 1) {
        const TfDivergence *divergence = vec_at(&compare.divergences, 0);
        CHECK(str_equal(divergence->symbol->name, STR_LIT("v_harm")) && divergence->at == 0x11);
        CHECK(divergence->tick[0] == 1 && divergence->tick[1] == 14);
        CHECK(divergence->value[0][0] == 0 && divergence->value[1][0] == 1);
        CHECK(!divergence->written[0] && !divergence->written[1]);
        CHECK(divergence->uses == TF_FACT_INDEX && divergence->only == 0);
        /* 0x12 takes its address from v_harm: element 0 in A, element 1 in B */
        const TfMovedWrite *moved = &divergence->moved;
        CHECK(moved->is_found && moved->at == 0x12 && moved->column == 0);
        CHECK(moved->write[0].tick == 2 && moved->write[0].address == V_TABLE);
        CHECK(moved->write[1].tick == 15 && moved->write[1].address == V_TABLE + 2);
    }

    const char *hidden[] = { "v_plain", "v_written", "v_rmw" };
    CHECK(compare.hidden.count == 3);
    if (compare.hidden.count == 3) {
        for (size_t i = 0; i < 3; i++) {
            const TfDivergence *other = vec_at(&compare.hidden, i);
            CHECK(str_equal(other->symbol->name, str_from_cstr(hidden[i])));
        }
        const TfDivergence *written = vec_at(&compare.hidden, 1);
        CHECK(written->written[0] && written->written[1]);
        const TfDivergence *rmw = vec_at(&compare.hidden, 2);
        CHECK(rmw->at == 0x16 && rmw->value[0][0] == 6 && rmw->value[1][0] == 10);
    }

    /* moving: the same instruction in the other stretch; inside the body only A ran, B stays
       at the end of the block before it */
    CHECK(tf_compare_other_tick(&compare, TF_SIDE_A, 3) == 16);
    CHECK(tf_compare_other_tick(&compare, TF_SIDE_A, 8) == 20);
    CHECK(tf_compare_other_tick(&compare, TF_SIDE_B, 21) == 10);
    CHECK(tf_compare_other_tick(&compare, TF_SIDE_B, 16) == 3);
    /* whole stretches read: lined up to their ends */
    CHECK(!compare.side[0].is_truncated && compare.side[0].aligned_to == 12);
    CHECK(!compare.side[1].is_truncated && compare.side[1].aligned_to == 23);

    /* one run per stretch: A is one run (whole), B is cut after its first run (13-20) and is
       lined up only to there (the window shows the rest as plain flow) */
    tf_compare_build_with(&compare, &recording, &info, &machine, (TfSpan){ 0, 12 },
                          (TfSpan){ 13, 23 }, 1);
    CHECK(!compare.side[0].is_truncated && compare.side[0].aligned_to == 12);
    CHECK(compare.side[1].is_truncated && compare.side[1].runs.count == 1);
    CHECK(compare.side[1].aligned_to == 21);

    tf_compare_free(&compare);
    CHECK(!tf_compare_is_current(&compare, &recording));
    tf_recording_free(&recording);
    arena_free(&arena);
}

int main(void) {
    test_align();
    test_compare();
    return check_exit_code();
}
