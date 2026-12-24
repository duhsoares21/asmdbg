/*
 * tests/test_tflow.c — the .tflow file: a recording whose ring wrapped many times, saved and
 * read back, must answer every value, last write, run and write exactly as before; the info
 * (sources, lines, symbols, facts) must come back the same; chunks a reader does not know are
 * skipped; damaged, cut and newer files are refused with a message.
 *
 * TEST_TEMP_DIR (the tests' build folder) holds the files.
 */
#include <string.h>

#include "base/file.h"
#include "tests/check.h"
#include "timeflow/replay.h"
#include "timeflow/tflow.h"

enum { SIZE = 64, TICKS = 6000 };

static const Str CORRUPT = { "cut.tflow: gravacao incompleta ou corrompida", 44 };

static Str temp_path(Arena *arena, const char *name) {
    return str_format(arena, "%s\\%s", TEST_TEMP_DIR, name);
}

/* A recording that filled a small ring many times, with a run left open. */
static void record(TfRecording *recording) {
    uint8_t memory[SIZE];
    for (int i = 0; i < SIZE; i++) {
        memory[i] = (uint8_t)(i * 3);
    }
    tf_recording_init(recording, 0x500, memory, SIZE, TF_JOURNAL_MIN);
    uint32_t seed = 777;
    for (uint64_t tick = 0; tick < TICKS; tick++) {
        tf_recording_instruction(recording, 2, 0x10 + tick % 5, tick % 5 != 0);
        seed = seed * 1103515245u + 12345u;
        uint8_t bytes[3] = { (uint8_t)seed, (uint8_t)(seed >> 8), (uint8_t)(seed >> 16) };
        tf_recording_add_write(recording, tick, 0x10 + tick % 5, 0x500 + (seed >> 20) % (SIZE - 3),
                               (TfOrigin)(tick % 3), bytes, 1 + tick % 3);
    }
}

static void fill_info(TfInfo *info) {
    info->machine = STR_LIT("dos");
    info->program = STR_LIT("C:\\proj\\build\\x.com");
    info->root = STR_LIT("C:\\proj");
    info->ring = 4u << 20;
    uint32_t main_asm = tf_info_add_source(info, STR_LIT("C:\\proj\\src\\main.asm"),
                                           STR_LIT("start:\n    mov ax, [n]\n"));
    uint32_t inc = tf_info_add_source(info, STR_LIT("C:\\proj\\src\\x.inc"), (Str){ "\0x", 2 });
    CHECK(tf_info_add_source(info, STR_LIT("C:\\proj\\src\\main.asm"), STR_LIT("")) == main_asm);
    tf_info_add_line(info, 0x13, 2, inc, 4, STR_LIT("inc bx"));
    tf_info_add_line(info, 0x10, 3, main_asm, 2, STR_LIT("mov ax, [n]"));
    tf_info_add_line(info, 0x18, 1, main_asm, 2, STR_LIT("mov ax, [n]"));
    tf_info_add_symbol(info, STR_LIT("n"), 0x520, 2);
    tf_info_add_symbol(info, STR_LIT("start"), 0x10, 1);
    tf_info_add_symbol(info, STR_LIT("n"), 0x521, 4);        /* last address and size win */
    tf_info_add_fact(info, 0x13, STR_LIT("n"), TF_FACT_INDEX);
    tf_info_add_fact(info, 0x10, STR_LIT("n"), TF_FACT_READ | TF_FACT_CONDITION | TF_FACT_LOOP);
    tf_info_finish(info);
}

static void check_info(const TfInfo *info) {
    CHECK_STR(info->machine, STR_LIT("dos"));
    CHECK_STR(info->program, STR_LIT("C:\\proj\\build\\x.com"));
    CHECK_STR(info->root, STR_LIT("C:\\proj"));
    CHECK(info->ring == 4u << 20);
    CHECK(info->sources.count == 2);
    const TfSource *inc = tf_info_source(info, STR_LIT("c:/PROJ/src/X.INC"));
    CHECK(inc != nullptr && inc->text.length == 2 && inc->text.data[0] == 0);
    CHECK(tf_info_source(info, STR_LIT("C:\\outra\\main.asm")) == nullptr);

    const TfLine *line = tf_info_line_at(info, 0x12);
    CHECK(line != nullptr && line->line == 2 && line->address == 0x10);
    CHECK_STR(line->text, STR_LIT("mov ax, [n]"));
    CHECK(tf_info_line_at(info, 0x13)->line == 4 && tf_info_line_at(info, 0x14)->line == 4);
    CHECK(tf_info_line_at(info, 0x15) == nullptr && tf_info_line_at(info, 0x0F) == nullptr);
    Arena arena;
    arena_init(&arena, 4096);
    Vec addresses = tf_info_addresses_for(info, &arena, STR_LIT("c:/proj/src/MAIN.asm"), 2);
    CHECK(addresses.count == 2 && *(uint64_t *)vec_at(&addresses, 0) == 0x10
          && *(uint64_t *)vec_at(&addresses, 1) == 0x18);
    CHECK(tf_info_addresses_for(info, &arena, STR_LIT("C:\\proj\\src\\main.asm"), 3).count == 0);
    arena_free(&arena);

    CHECK(info->symbols.count == 2);
    const TfSymbol *n = tf_info_symbol(info, STR_LIT("n"));
    CHECK(n != nullptr && n->address == 0x521 && n->size == 4);
    CHECK_STR(((TfSymbol *)vec_at(&info->symbols, 0))->name, STR_LIT("n"));
    CHECK(tf_info_symbol(info, STR_LIT("N")) == nullptr);
    CHECK(info->facts.count == 2);
    const TfFact *first = vec_at(&info->facts, 0);
    CHECK(first->address == 0x10);
    CHECK(first->flags == (TF_FACT_READ | TF_FACT_CONDITION | TF_FACT_LOOP));
    CHECK(((TfFact *)vec_at(&info->facts, 1))->flags == TF_FACT_INDEX);
}

static bool same_runs(const Vec *a, const Vec *b) {
    return a->count == b->count && memcmp(a->items, b->items, a->count * sizeof(TfRun)) == 0;
}

/* Writes compared field by field and by their bytes (positions differ after reading). */
static bool same_writes(const TfRecording *ra, const Vec *a, const TfRecording *rb, const Vec *b) {
    if (a->count != b->count) {
        return false;
    }
    for (size_t i = 0; i < a->count; i++) {
        const TfWrite *x = vec_at(a, i);
        const TfWrite *y = vec_at(b, i);
        uint8_t bx[8];
        uint8_t by[8];
        tf_recording_read(ra, x->data, bx, x->size);
        tf_recording_read(rb, y->data, by, y->size);
        if (x->tick != y->tick || x->at != y->at || x->address != y->address
            || x->size != y->size || x->origin != y->origin || memcmp(bx, by, x->size) != 0) {
            return false;
        }
    }
    return true;
}

static void test_round_trip(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfRecording recording;
    record(&recording);
    CHECK(recording.dropped_writes > 0 && recording.has_open);
    CHECK(recording.first % recording.journal_size != 0);     /* the ring wrapped */
    TfInfo info;
    tf_info_init(&info, &arena);
    fill_info(&info);
    check_info(&info);

    Str path = temp_path(&arena, "round.tflow");
    Error error;
    CHECK(tf_file_save(path, &info, &recording, &error));
    TfInfo loaded_info;
    TfRecording loaded;
    CHECK(tf_file_load(path, &arena, &loaded_info, &loaded, &error));
    check_info(&loaded_info);

    CHECK(loaded.base_tick == recording.base_tick && loaded.now_tick == recording.now_tick);
    CHECK(loaded.run_count == recording.run_count && loaded.write_count == recording.write_count);
    CHECK(loaded.dropped_runs == recording.dropped_runs);
    CHECK(loaded.dropped_writes == recording.dropped_writes);
    CHECK(loaded.has_open && memcmp(&loaded.open, &recording.open, sizeof loaded.open) == 0);
    CHECK(loaded.memory_start == 0x500 && loaded.memory_size == SIZE);
    CHECK(tf_recording_used(&loaded) == tf_recording_used(&recording));

    int wrong = 0;
    for (uint64_t tick = recording.base_tick; tick <= recording.now_tick; tick++) {
        uint8_t a[SIZE];
        uint8_t b[SIZE];
        CHECK(tf_replay_value(&recording, tick, 0x500, SIZE, a));
        CHECK(tf_replay_value(&loaded, tick, 0x500, SIZE, b));
        wrong += memcmp(a, b, SIZE) != 0;
        TfWrite wa;
        TfWrite wb;
        bool has_a = tf_replay_last_write(&recording, tick, 0x520, 2, &wa);
        bool has_b = tf_replay_last_write(&loaded, tick, 0x520, 2, &wb);
        wrong += has_a != has_b || (has_a && (wa.tick != wb.tick || wa.address != wb.address));
    }
    CHECK(wrong == 0);
    Vec runs_a;
    Vec runs_b;
    Vec writes_a;
    Vec writes_b;
    (void)tf_replay_runs(&recording, &arena, 0, TICKS, 0, &runs_a);
    (void)tf_replay_runs(&loaded, &arena, 0, TICKS, 0, &runs_b);
    (void)tf_replay_writes(&recording, &arena, 0, TICKS, 0, &writes_a);
    (void)tf_replay_writes(&loaded, &arena, 0, TICKS, 0, &writes_b);
    CHECK(runs_a.count > 100 && same_runs(&runs_a, &runs_b));
    CHECK(writes_a.count > 100 && same_writes(&recording, &writes_a, &loaded, &writes_b));

    /* Saving what was read gives the same file. */
    Str again = temp_path(&arena, "again.tflow");
    CHECK(tf_file_save(again, &loaded_info, &loaded, &error));
    Str first_bytes;
    Str second_bytes;
    CHECK(file_read_all(&arena, path, &first_bytes, &error));
    CHECK(file_read_all(&arena, again, &second_bytes, &error));
    CHECK(str_equal(first_bytes, second_bytes));
    tf_recording_free(&loaded);
    tf_recording_free(&recording);
    arena_free(&arena);
}

/* x86-64 parts (phase FX4b2): memory changed outside the recording and hidden writers. */
static void test_outside_round_trip(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfRecording recording;
    record(&recording);
    TfInfo info;
    tf_info_init(&info, &arena);
    fill_info(&info);
    tf_info_add_jump(&info, 0x18);
    TfOutside outside = { .tick = 40, .address = 0x521, .size = 3, .since = 12,
                          .since_start = true };
    tf_info_add_outside(&info, &outside);
    tf_info_add_hidden(&info, 0x18, TF_HIDDEN_UNSEEN, (Str){ 0 }, (Str){ 0 });
    tf_info_add_hidden(&info, 0x10, TF_HIDDEN_CALL, STR_LIT("SDL_PollEvent"),
                       STR_LIT("SDL3.dll"));
    tf_info_finish(&info);
    CHECK(((TfHiddenWriter *)vec_at(&info.hidden, 0))->address == 0x10);    /* by address */

    Str path = temp_path(&arena, "outside.tflow");
    Error error;
    CHECK(tf_file_save(path, &info, &recording, &error));
    TfInfo loaded_info;
    TfRecording loaded;
    CHECK(tf_file_load(path, &arena, &loaded_info, &loaded, &error));
    CHECK(loaded_info.view.length == 0);           /* no VIEW chunk without a view */
    CHECK(loaded_info.outside.count == 1);
    const TfOutside *back = vec_at(&loaded_info.outside, 0);
    CHECK(back->tick == 40 && back->address == 0x521 && back->size == 3 && back->since == 12
          && back->since_start);
    CHECK(loaded_info.hidden.count == 2);
    const TfHiddenWriter *call = vec_at(&loaded_info.hidden, 0);
    CHECK(call->address == 0x10 && call->kind == TF_HIDDEN_CALL);
    CHECK_STR(call->callee, STR_LIT("SDL_PollEvent"));
    CHECK_STR(call->library, STR_LIT("SDL3.dll"));
    const TfHiddenWriter *unseen = vec_at(&loaded_info.hidden, 1);
    CHECK(unseen->address == 0x18 && unseen->kind == TF_HIDDEN_UNSEEN
          && unseen->callee.length == 0 && unseen->library.length == 0);
    tf_recording_free(&loaded);
    tf_recording_free(&recording);
    arena_free(&arena);
}

/* The window's state (phase FX4e): kept as is, saved again unchanged, removable. */
static void test_view_round_trip(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfRecording recording;
    record(&recording);
    TfInfo info;
    tf_info_init(&info, &arena);
    fill_info(&info);
    Str text = STR_LIT("{\"pinned\": [\"total\"], \"groups\": [{\"x\": 0.25}], \"ç\": \"é\"}");
    tf_info_set_view(&info, text);
    Str path = temp_path(&arena, "view.tflow");
    Error error;
    CHECK(tf_file_save(path, &info, &recording, &error));
    TfInfo loaded_info;
    TfRecording loaded;
    CHECK(tf_file_load(path, &arena, &loaded_info, &loaded, &error));
    CHECK_STR(loaded_info.view, text);
    check_info(&loaded_info);
    tf_info_set_view(&loaded_info, (Str){ 0 });
    CHECK(tf_file_save(path, &loaded_info, &loaded, &error));
    tf_recording_free(&loaded);
    CHECK(tf_file_load(path, &arena, &loaded_info, &loaded, &error));
    CHECK(loaded_info.view.length == 0);
    tf_recording_free(&loaded);
    tf_recording_free(&recording);
    arena_free(&arena);
}

static void put_u64(char *out, uint64_t value) {
    for (int i = 0; i < 8; i++) {
        out[i] = (char)(value >> (8 * i));
    }
}

static void test_damaged_files(void) {
    Arena arena;
    arena_init(&arena, 64 * 1024);
    TfRecording recording;
    record(&recording);
    TfInfo info;
    tf_info_init(&info, &arena);
    fill_info(&info);
    Str path = temp_path(&arena, "ok.tflow");
    Error error;
    CHECK(tf_file_save(path, &info, &recording, &error));
    tf_recording_free(&recording);
    Str bytes;
    CHECK(file_read_all(&arena, path, &bytes, &error));

    /* An unknown chunk right after the header is skipped. */
    char *extended = arena_alloc(&arena, bytes.length + 12 + 5);
    memcpy(extended, bytes.data, 12);
    memcpy(extended + 12, "ZZZZ", 4);
    put_u64(extended + 16, 5);
    memcpy(extended + 24, "abcde", 5);
    memcpy(extended + 29, bytes.data + 12, bytes.length - 12);
    Str other = temp_path(&arena, "extended.tflow");
    CHECK(file_write_all(other, (Str){ extended, bytes.length + 17 }, &error));
    TfInfo read_info;
    TfRecording read;
    CHECK(tf_file_load(other, &arena, &read_info, &read, &error));
    if (read.journal != nullptr) {
        check_info(&read_info);
        CHECK(read.now_tick == TICKS);
        tf_recording_free(&read);
    }

    /* Cut before END, cut in the middle, a newer version, not a recording, missing file. */
    Str cut = temp_path(&arena, "cut.tflow");
    CHECK(file_write_all(cut, str_slice(bytes, 0, bytes.length - 12), &error));
    CHECK(!tf_file_load(cut, &arena, &read_info, &read, &error));
    CHECK_STR(str_from_cstr(error.message), CORRUPT);
    CHECK(read.journal == nullptr);
    CHECK(file_write_all(cut, str_slice(bytes, 0, bytes.length / 2), &error));
    CHECK(!tf_file_load(cut, &arena, &read_info, &read, &error));
    CHECK_STR(str_from_cstr(error.message), CORRUPT);

    char *newer = arena_alloc(&arena, bytes.length);
    memcpy(newer, bytes.data, bytes.length);
    newer[8] = 2;
    CHECK(file_write_all(cut, (Str){ newer, bytes.length }, &error));
    CHECK(!tf_file_load(cut, &arena, &read_info, &read, &error));
    CHECK_STR(str_from_cstr(error.message),
              STR_LIT("cut.tflow: gravacao da versao 2 do formato; este asmdbg le ate a 1: "
                      "atualize o asmdbg"));
    CHECK(file_write_all(cut, STR_LIT("org 100h\n"), &error));
    CHECK(!tf_file_load(cut, &arena, &read_info, &read, &error));
    CHECK_STR(str_from_cstr(error.message), STR_LIT("cut.tflow: nao e uma gravacao do TimeFlow"));
    CHECK(!tf_file_load(temp_path(&arena, "nada.tflow"), &arena, &read_info, &read, &error));
    CHECK(str_starts_with(str_from_cstr(error.message), STR_LIT("nao foi possivel abrir ")));
    arena_free(&arena);
}

int main(void) {
    test_round_trip();
    test_outside_round_trip();
    test_view_round_trip();
    test_damaged_files();
    return check_exit_code();
}
