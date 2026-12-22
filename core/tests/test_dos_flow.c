/*
 * tests/test_dos_flow.c — the TimeFlow recording of the DOS machine checked against the
 * real execution: a second machine runs the same program for exactly t instructions and its
 * memory must equal the recording's rebuilt memory at tick t, all 1 MiB, for every t; the
 * last write the recording names must be the last instruction a write watchpoint stopped
 * on. Also the runs, the passes through a label, the origin of each write and the end of
 * the recording when going back in time.
 *
 * TEST_TEMP_DIR (the tests' build folder) is the machine's current folder.
 */
#include <string.h>

#include "dos/machine.h"
#include "tests/check.h"
#include "timeflow/replay.h"

static DosMachine machine;
static DosMachine oracle;

static const DosRunUntil NO_UNTIL = { 0 };

/*
 *  0100 start:  mov cx, 5               0118 jnz inner
 *  0103 outer:  mov word [counter], 0   011A push cx
 *  0109         mov bx, 3               011B mov ah, 02h
 *  010C inner:  inc word [counter]      011D mov dl, '*'
 *  0110         mov al, [counter]       011F int 21h
 *  0113         mov [table+bx], al      0121 pop cx
 *  0117         dec bx                  0122 call sub1
 *                                       0125 loop outer
 *  0127 mov ax, 4C00h / 012A int 21h / 012C sub1: mov [last], cx / 0130 ret
 *  0131 counter dw 0 / 0133 table db 0, 0, 0, 0 / 0137 last dw 0
 */
static const uint8_t PROGRAM[] = {
    0xB9, 0x05, 0x00, 0xC7, 0x06, 0x31, 0x01, 0x00, 0x00, 0xBB, 0x03, 0x00, 0xFF, 0x06, 0x31,
    0x01, 0xA0, 0x31, 0x01, 0x88, 0x87, 0x33, 0x01, 0x4B, 0x75, 0xF2, 0x51, 0xB4, 0x02, 0xB2,
    0x2A, 0xCD, 0x21, 0x59, 0xE8, 0x07, 0x00, 0xE2, 0xDC, 0xB8, 0x00, 0x4C, 0xCD, 0x21, 0x89,
    0x0E, 0x37, 0x01, 0xC3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
constexpr uint64_t PROGRAM_TICKS = 133;     /* 1 + 5 * 26 + 2 */

static uint32_t psp_linear(uint16_t offset) {
    return ((uint32_t)DOS_PSP_SEGMENT << 4) + offset;
}

static void load(DosMachine *target) {
    dos_machine_init(target, STR_LIT(TEST_TEMP_DIR), false, false);
    Error error;
    CHECK(dos_machine_load_com(target, PROGRAM, sizeof PROGRAM, STR_LIT(""),
                               STR_LIT("teste.com"), &error));
}

static const TfRecording *record_whole_program(void) {
    load(&machine);
    dos_machine_start_flow(&machine, 0);
    DosRunStop stop = dos_machine_run(&machine, 0, true, NO_UNTIL);
    CHECK(stop.reason == DOS_STOP_EXITED);
    return dos_machine_flow(&machine);
}

/* Every byte of memory at every tick equals a real run stopped there. */
static void test_values_match_the_real_execution(void) {
    const TfRecording *recording = record_whole_program();
    CHECK(recording->now_tick == PROGRAM_TICKS && recording->base_tick == 0);
    static uint8_t rebuilt[DOS_MEMORY_SIZE];
    int wrong_ticks = 0;
    for (uint64_t tick = 0; tick <= PROGRAM_TICKS; tick++) {
        load(&oracle);
        if (tick > 0) {
            DosRunStop stop = dos_machine_run(&oracle, tick, true, NO_UNTIL);
            CHECK(stop.reason == (tick == PROGRAM_TICKS ? DOS_STOP_EXITED : DOS_STOP_STEP));
        }
        for (uint32_t at = 0; at < DOS_MEMORY_SIZE; at += TF_VALUE_MAX) {
            CHECK(tf_replay_value(recording, tick, at, TF_VALUE_MAX, rebuilt + at));
        }
        wrong_ticks += memcmp(rebuilt, oracle.memory, DOS_MEMORY_SIZE) != 0;
        dos_machine_free(&oracle);
    }
    CHECK(wrong_ticks == 0);
    dos_machine_free(&machine);
}

/* The last write before each tick is the last instruction a write watchpoint stopped on. */
static void test_last_write_matches_a_watchpoint(void) {
    const TfRecording *recording = record_whole_program();
    static const uint16_t watched[] = { 0x131, 0x136, 0x137 };   /* counter, table+3, last */
    for (size_t w = 0; w < sizeof watched / sizeof watched[0]; w++) {
        load(&oracle);
        DosWatch watch = { .id = 1, .start = psp_linear(watched[w]), .size = 1,
                           .kind = DOS_WATCH_WRITE };
        dos_machine_set_watches(&oracle, &watch, 1);
        int64_t last_hit = -1;
        int wrong = 0;
        for (uint64_t tick = 0; tick < PROGRAM_TICKS; tick++) {
            TfWrite write;
            bool has_write = tf_replay_last_write(recording, tick, watch.start, 1, &write);
            wrong += has_write != (last_hit >= 0) || (has_write && (int64_t)write.tick != last_hit);
            DosRunStop stop = dos_machine_run(&oracle, 1, true, NO_UNTIL);
            if (stop.reason == DOS_STOP_WATCH) {
                last_hit = (int64_t)tick;
            }
        }
        CHECK(last_hit > 0);
        CHECK(wrong == 0);
        dos_machine_free(&oracle);
    }

    /* `last` is written by sub1 with the program's own instruction, at 012C. */
    TfWrite write;
    CHECK(tf_replay_last_write(recording, PROGRAM_TICKS, psp_linear(0x137), 2, &write));
    CHECK(write.at == psp_linear(0x12C) && write.origin == TF_ORIGIN_PROGRAM && write.size == 2);
    uint8_t value[2];
    CHECK(tf_replay_value(recording, write.tick + 1, psp_linear(0x137), 2, value));
    CHECK(value[0] == 1 && value[1] == 0);                       /* cx in the last pass */
    CHECK(tf_replay_value(recording, write.tick, psp_linear(0x137), 2, value));
    CHECK(value[0] == 2 && value[1] == 0);                       /* the pass before */

    /* The '*' reaches the text screen through DOS: the system wrote it, for the INT 21h. */
    CHECK(tf_replay_last_write(recording, PROGRAM_TICKS, 0xB8000, 1, &write));
    CHECK(write.origin == TF_ORIGIN_SYSTEM && write.at == psp_linear(0x11F));
    dos_machine_free(&machine);
}

static void test_runs_and_frames(void) {
    const TfRecording *recording = record_whole_program();
    Arena arena;
    arena_init(&arena, 64 * 1024);
    Vec runs;
    CHECK(!tf_replay_runs(recording, &arena, 0, PROGRAM_TICKS, 0, &runs));
    uint64_t instructions = 0;
    for (size_t i = 0; i < runs.count; i++) {
        const TfRun *run = vec_at(&runs, i);
        CHECK(run->tick == instructions);
        Vec addresses;
        dos_flow_run_addresses(recording, run, &arena, &addresses);
        CHECK(addresses.count == run->count);
        CHECK(*(uint32_t *)vec_at(&addresses, addresses.count - 1) == run->last);
        instructions += run->count;
    }
    CHECK(instructions == PROGRAM_TICKS);
    const TfRun *first = vec_at(&runs, 0);
    CHECK(first->start == psp_linear(0x100) && first->last == psp_linear(0x118));
    CHECK(first->count == 8 && first->segment == DOS_PSP_SEGMENT);

    /* `outer` is entered once without a jump (mid-run) and four times by LOOP. */
    Vec ticks;
    tf_replay_passes(recording, &arena, psp_linear(0x103), dos_flow_index_in_run,
                     (void *)recording, &ticks);
    CHECK(ticks.count == 5 && *(uint64_t *)vec_at(&ticks, 0) == 1);
    CHECK(*(uint64_t *)vec_at(&ticks, 1) == 27);
    tf_replay_passes(recording, &arena, psp_linear(0x10C), dos_flow_index_in_run,
                     (void *)recording, &ticks);
    CHECK(ticks.count == 15);
    tf_replay_passes(recording, &arena, psp_linear(0x10D), dos_flow_index_in_run,
                     (void *)recording, &ticks);
    CHECK(ticks.count == 0);                    /* not where an instruction starts */
    arena_free(&arena);
    dos_machine_free(&machine);
}

/* Recording from a stop in the middle, a write by the debugger, and the end of the
   recording when going back. */
static void test_debugger_writes_and_going_back(void) {
    load(&machine);
    dos_machine_enable_history(&machine, 1000);
    CHECK(dos_machine_run(&machine, 10, true, NO_UNTIL).reason == DOS_STOP_STEP);
    dos_machine_start_flow(&machine, 0);
    CHECK(dos_machine_run(&machine, 5, true, NO_UNTIL).reason == DOS_STOP_STEP);
    uint8_t poked = 0x5A;
    dos_machine_write(&machine, psp_linear(0x133), &poked, 1);
    const TfRecording *recording = dos_machine_flow(&machine);
    CHECK(recording->now_tick == 5);
    TfWrite write;
    CHECK(tf_replay_last_write(recording, 5, psp_linear(0x133), 1, &write));
    CHECK(write.origin == TF_ORIGIN_DEBUGGER && write.tick == 4);
    uint8_t value;
    CHECK(tf_replay_value(recording, 5, psp_linear(0x133), 1, &value) && value == 0x5A);

    CHECK(dos_machine_run(&machine, 3, true, NO_UNTIL).reason == DOS_STOP_STEP);
    CHECK(dos_machine_is_recording_flow(&machine));
    CHECK(dos_machine_undo(&machine) == nullptr);
    CHECK(!dos_machine_is_recording_flow(&machine));
    recording = dos_machine_flow(&machine);
    CHECK(recording->now_tick == 8 && !recording->has_open);
    CHECK(dos_machine_run(&machine, 2, true, NO_UNTIL).reason == DOS_STOP_STEP);
    CHECK(dos_machine_flow(&machine)->now_tick == 8);   /* no longer recording */
    dos_machine_free(&machine);
}

/*
 *  0100 mov ax, 0013h / int 10h          mode 13h: the BIOS sets the default palette
 *  0105 mov dx, 3C8h / mov al, 5 / out dx, al / inc dx
 *  010C mov al, 63 / out dx, al / mov al, 1 / out dx, al / mov al, 2 / out dx, al
 *  0115 mov ax, 1010h / mov bx, 7 / mov dh, 10 / mov ch, 11 / mov cl, 12 / int 10h
 *  0123 mov ax, 4C00h / int 21h
 */
static const uint8_t PALETTE_PROGRAM[] = {
    0xB8, 0x13, 0x00, 0xCD, 0x10, 0xBA, 0xC8, 0x03, 0xB0, 0x05, 0xEE, 0x42, 0xB0, 0x3F, 0xEE,
    0xB0, 0x01, 0xEE, 0xB0, 0x02, 0xEE, 0xB8, 0x10, 0x10, 0xBB, 0x07, 0x00, 0xB6, 0x0A, 0xB5,
    0x0B, 0xB1, 0x0C, 0xCD, 0x10, 0xB8, 0x00, 0x4C, 0xCD, 0x21,
};

static void load_palette_program(DosMachine *target) {
    dos_machine_init(target, STR_LIT(TEST_TEMP_DIR), false, false);
    Error error;
    CHECK(dos_machine_load_com(target, PALETTE_PROGRAM, sizeof PALETTE_PROGRAM, STR_LIT(""),
                               STR_LIT("paleta.com"), &error));
}

/* The palette after DOS_MEMORY_SIZE is recorded like memory: at every tick it equals the
   palette of a real run stopped there, and each change names its writer. */
static void test_palette_matches_the_real_execution(void) {
    load_palette_program(&machine);
    uint8_t before[DOS_FLOW_PALETTE_SIZE];
    memcpy(before, machine.palette.colors, sizeof before);
    dos_machine_start_flow(&machine, 0);
    CHECK(dos_machine_run(&machine, 0, true, NO_UNTIL).reason == DOS_STOP_EXITED);
    const TfRecording *recording = dos_machine_flow(&machine);
    CHECK(recording->memory_size == DOS_FLOW_MEMORY_SIZE);
    uint64_t total = recording->now_tick;
    CHECK(total == 20);
    int wrong_ticks = 0;
    for (uint64_t tick = 0; tick <= total; tick++) {
        load_palette_program(&oracle);
        if (tick > 0) {
            DosRunStop stop = dos_machine_run(&oracle, tick, true, NO_UNTIL);
            CHECK(stop.reason == (tick == total ? DOS_STOP_EXITED : DOS_STOP_STEP));
        }
        uint8_t rebuilt[DOS_FLOW_PALETTE_SIZE];
        CHECK(tf_replay_value(recording, tick, DOS_FLOW_PALETTE, sizeof rebuilt, rebuilt));
        wrong_ticks += memcmp(rebuilt, oracle.palette.colors, sizeof rebuilt) != 0;
        dos_machine_free(&oracle);
    }
    CHECK(wrong_ticks == 0);
    CHECK(memcmp(before, machine.palette.colors, sizeof before) != 0);

    TfWrite write;
    CHECK(tf_replay_last_write(recording, total, DOS_FLOW_PALETTE + 5 * 3, 3, &write));
    CHECK(write.origin == TF_ORIGIN_PROGRAM && write.at == psp_linear(0x114));
    CHECK(tf_replay_last_write(recording, total, DOS_FLOW_PALETTE + 7 * 3, 3, &write));
    CHECK(write.origin == TF_ORIGIN_SYSTEM && write.at == psp_linear(0x121));
    CHECK(!tf_replay_last_write(recording, total, DOS_FLOW_PALETTE + 6 * 3, 3, &write));
    dos_machine_free(&machine);
}

int main(void) {
    test_palette_matches_the_real_execution();
    test_values_match_the_real_execution();
    test_last_write_matches_a_watchpoint();
    test_runs_and_frames();
    test_debugger_writes_and_going_back();
    return check_exit_code();
}
