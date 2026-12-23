/*
 * tests/test_timeflow_screens.c — the screen of an x86-64 recording (phase FX3b): the
 * compression of a captured image gives back the same bytes, the store of captures keeps to
 * its budget by dropping the oldest, finds the capture of any frame (the last one at or
 * before it), and a .tflow keeps the captures, the frame marker and the jumps; a reader that
 * does not ask for the captures skips them.
 *
 * TEST_TEMP_DIR (the tests' build folder) holds the files.
 */
#include <string.h>

#include "base/compress.h"
#include "tests/check.h"
#include "timeflow/screens.h"
#include "timeflow/tflow.h"

enum { WIDTH = 540, HEIGHT = 800 };

/* A frame like a game's: flat background, a grid of blocks, a ball at `frame`. */
static void draw(uint32_t *pixels, int frame) {
    for (int y = 0; y < HEIGHT; y++) {
        for (int x = 0; x < WIDTH; x++) {
            bool is_block = y > 70 && y < 220 && (x % 63) < 57 && (y % 30) < 22;
            pixels[y * WIDTH + x] = is_block ? 0xFF2050E0u : 0xFF101018u;
        }
    }
    for (int dy = 0; dy < 12; dy++) {
        for (int dx = 0; dx < 12; dx++) {
            pixels[(300 + dy) * WIDTH + (frame * 3) % (WIDTH - 12) + dx] = 0xFF3EA4DBu;
        }
    }
}

static void test_compression(void) {
    Arena arena;
    arena_init(&arena, 1u << 20);
    size_t size = (size_t)WIDTH * HEIGHT * 4;
    uint32_t *pixels = arena_alloc(&arena, size);
    draw(pixels, 7);
    Str packed;
    Error error;
    CHECK(compress_fast(&arena, pixels, size, &packed, &error));
    CHECK(packed.length > 0 && packed.length < size / 20);
    uint32_t *back = arena_alloc(&arena, size);
    CHECK(compress_expand(packed, back, size, &error));
    CHECK(memcmp(back, pixels, size) == 0);
    CHECK(!compress_expand(packed, back, size - 4, &error));
    arena_free(&arena);
}

static Str bytes_of(Arena *arena, size_t size, uint8_t fill) {
    char *data = arena_alloc(arena, size);
    memset(data, fill, size);
    return (Str){ data, size };
}

static void test_budget_and_lookup(void) {
    Arena arena;
    arena_init(&arena, 1u << 20);
    TfScreens screens;
    tf_screens_init(&screens, 20u << 20);
    CHECK(tf_screens_find(&screens, 5) == nullptr && tf_screens_last(&screens) == nullptr);
    CHECK(!tf_screens_add(&screens, 0, 0, 1, 1, bytes_of(&arena, 21u << 20, 1)));
    for (uint64_t frame = 10; frame < 10 + 3 * 40; frame += 3) {
        CHECK(tf_screens_add(&screens, frame, (uint32_t)frame, 8, 8,
                             bytes_of(&arena, 1u << 20, (uint8_t)frame)));
        CHECK(screens.used <= screens.budget);
    }
    CHECK(screens.dropped > 0);
    CHECK(tf_screens_count(&screens) + screens.dropped == 40);
    const TfCapture *oldest = tf_screens_at(&screens, 0);
    CHECK(oldest->frame == 10 + 3 * screens.dropped);
    CHECK(tf_screens_find(&screens, oldest->frame - 1) == nullptr);
    CHECK(tf_screens_find(&screens, oldest->frame) == oldest);
    const TfCapture *between = tf_screens_find(&screens, oldest->frame + 2);
    CHECK(between == oldest);
    CHECK(tf_screens_find(&screens, oldest->frame + 3)->frame == oldest->frame + 3);
    const TfCapture *last = tf_screens_last(&screens);
    CHECK(last->frame == 10 + 3 * 39 && tf_screens_find(&screens, 100000) == last);
    CHECK(last->data.length == 1u << 20 && (uint8_t)last->data.data[0] == (uint8_t)last->frame);
    tf_screens_free(&screens);
    arena_free(&arena);
}

static void test_file(void) {
    Arena arena;
    arena_init(&arena, 1u << 20);
    uint8_t memory[32] = { 1, 2, 3 };
    TfRecording recording;
    tf_recording_init(&recording, 0x140003000ull, memory, sizeof memory, TF_JOURNAL_MIN);
    for (int i = 0; i < 50; i++) {
        (void)tf_recording_open_run(&recording, 0, 0x140001000ull, 0x140001010ull, 4);
        uint8_t value = (uint8_t)i;
        tf_recording_add_write(&recording, recording.now_tick - 2, 0x140001008ull,
                               0x140003004ull, TF_ORIGIN_PROGRAM, &value, 1);
    }
    tf_recording_close_run(&recording);
    TfInfo info;
    tf_info_init(&info, &arena);
    info.machine = STR_LIT("x64");
    info.program = STR_LIT("C:\\p\\build-timeflow\\x.exe");
    info.root = STR_LIT("C:\\p");
    tf_info_add_jump(&info, 0x140001010ull);
    tf_info_add_jump(&info, 0x140001004ull);
    info.frame_address = 0x140001000ull;
    info.first_frame = 3;
    tf_info_finish(&info);
    CHECK(tf_info_is_jump(&info, 0x140001004ull) && tf_info_is_jump(&info, 0x140001010ull));
    CHECK(!tf_info_is_jump(&info, 0x140001008ull));

    size_t size = (size_t)WIDTH * HEIGHT * 4;
    uint32_t *pixels = arena_alloc(&arena, size);
    TfScreens screens;
    tf_screens_init(&screens, 64u << 20);
    Error error;
    for (int frame = 3; frame < 9; frame += 2) {
        draw(pixels, frame);
        Str packed;
        CHECK(compress_fast(&arena, pixels, size, &packed, &error));
        CHECK(tf_screens_add(&screens, (uint64_t)frame, (uint32_t)frame * 7, WIDTH, HEIGHT,
                             packed));
    }
    Str path = str_format(&arena, "%s\\screens.tflow", TEST_TEMP_DIR);
    CHECK(tf_file_save_with(path, &info, &recording, &screens, &error));

    TfInfo read_info;
    TfRecording read;
    TfScreens read_screens;
    CHECK(tf_file_load_with(path, &arena, &read_info, &read, &read_screens, &error));
    CHECK(read_info.frame_address == 0x140001000ull && read_info.first_frame == 3);
    CHECK(read_info.jumps.count == 2 && tf_info_is_jump(&read_info, 0x140001004ull));
    CHECK(tf_screens_count(&read_screens) == 3);
    const TfCapture *capture = tf_screens_find(&read_screens, 6);
    CHECK(capture != nullptr && capture->frame == 5 && capture->milliseconds == 35);
    CHECK(capture->width == WIDTH && capture->height == HEIGHT);
    uint32_t *back = arena_alloc(&arena, size);
    CHECK(compress_expand(capture->data, back, size, &error));
    draw(pixels, 5);
    CHECK(memcmp(back, pixels, size) == 0);
    CHECK(read.now_tick == recording.now_tick && read.write_count == recording.write_count);
    tf_recording_free(&read);
    tf_screens_free(&read_screens);

    /* A reader that does not ask for the captures skips them. */
    CHECK(tf_file_load(path, &arena, &read_info, &read, &error));
    CHECK(read_info.frame_address == 0x140001000ull && read.now_tick == recording.now_tick);
    CHECK(read_info.capture_address == 0);
    tf_recording_free(&read);

    /* The frame marker changed after recording (FX4d): the captures' marker goes too. */
    info.frame_address = 0x140001010ull;
    info.first_frame = 1;
    info.capture_address = 0x140001000ull;
    info.capture_first_frame = 3;
    CHECK(tf_file_save_with(path, &info, &recording, &screens, &error));
    CHECK(tf_file_load(path, &arena, &read_info, &read, &error));
    CHECK(read_info.frame_address == 0x140001010ull && read_info.first_frame == 1);
    CHECK(read_info.capture_address == 0x140001000ull && read_info.capture_first_frame == 3);
    CHECK(read_info.jumps.count == 2);
    tf_recording_free(&read);

    tf_screens_free(&screens);
    tf_recording_free(&recording);
    arena_free(&arena);
}

int main(void) {
    test_compression();
    test_budget_and_lookup();
    test_file();
    return check_exit_code();
}
