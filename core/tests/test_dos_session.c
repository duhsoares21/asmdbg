/*
 * tests/test_dos_session.c — a debugging session on small programs given as bytes, without a
 * source map. tests/test_core_dos_session.py compares much more against the Python session.
 *
 * TEST_TEMP_DIR (the tests' build folder) receives the programs.
 */
#include <string.h>

#include "base/file.h"
#include "dos/session.h"
#include "tests/check.h"

static DosSession session;

/*
 * 0100 mov ax, 1234h
 * 0103 call 010Dh
 * 0106 mov byte [0120h], 7
 * 010B int 20h
 * 010D inc ax
 * 010E ret
 */
static const uint8_t PROGRAM[] = { 0xB8, 0x34, 0x12, 0xE8, 0x07, 0x00, 0xC6, 0x06, 0x20,
                                   0x01, 0x07, 0xCD, 0x20, 0x40, 0xC3 };

/* xor bl, bl / div bl */
static const uint8_t DIVIDE[] = { 0x30, 0xDB, 0xF6, 0xF3 };

static constexpr uint32_t START = 0x8100;

static Str write_program(Arena *arena, const char *name, const uint8_t *bytes, size_t size) {
    Str path = str_format(arena, "%s/%s", TEST_TEMP_DIR, name);
    Error error;
    CHECK(file_write_all(path, (Str){ (const char *)bytes, size }, &error));
    return path;
}

static void check_error(bool ok, const Error *error, const char *message) {
    CHECK(!ok);
    CHECK_STR(str_from_cstr(error->message), str_from_cstr(message));
}

static void test_missing_program(void) {
    Error error;
    check_error(dos_session_init(&session, STR_LIT(TEST_TEMP_DIR "/nada.com"), STR_LIT(""),
                                 STR_LIT(""), nullptr, STR_LIT(""), false, &error),
                &error, "nada.com nao existe: compile o projeto primeiro");
}

static void test_breakpoints_steps_and_watches(Arena *arena) {
    Error error;
    Str program = write_program(arena, "sessao.com", PROGRAM, sizeof PROGRAM);
    CHECK(dos_session_init(&session, program, STR_LIT(""), STR_LIT(""), nullptr, STR_LIT(""),
                           false, &error));
    DosStop stop;
    CHECK(dos_session_start(&session, &stop, &error));
    CHECK(strcmp(stop.reason, "breakpoint-hit") == 0 && stop.address == START);
    CHECK_STR(stop.function, STR_LIT("start"));

    int id;
    CHECK(dos_session_break_insert(&session, STR_LIT("*0x810D"), &id, &error) && id == 1);
    check_error(dos_session_break_insert(&session, STR_LIT("rotina"), &id, &error), &error,
                "simbolo rotina nao encontrado");
    check_error(dos_session_break_insert(&session, STR_LIT("main.asm:3"), &id, &error), &error,
                "sem mapa do fonte");

    CHECK(dos_session_continue(&session, &stop, &error));
    CHECK(strcmp(stop.reason, "breakpoint-hit") == 0 && stop.breakpoint == 1);
    CHECK(stop.address == START + 0x0D);

    Vec frames;
    CHECK(dos_session_backtrace(&session, arena, 64, &frames, &error) && frames.count == 2);
    CHECK_STR(((DosFrame *)vec_at(&frames, 1))->function,
              STR_LIT("DOS (RET volta ao PSP:0000 = INT 20h)"));
    Vec words;
    CHECK(dos_session_stack_words(&session, arena, 24, &words, &error) && words.count == 2);
    CHECK(((DosStackWord *)vec_at(&words, 0))->value == 0x0106);

    CHECK(dos_session_finish(&session, &stop, &error));
    CHECK(strcmp(stop.reason, "end-stepping-range") == 0 && stop.address == START + 6);

    int watch_id;
    CHECK(dos_session_watch(&session, STR_LIT("0x8120,1"), STR_LIT("write"), &watch_id, &error));
    CHECK(watch_id == 1);                   /* watches count apart from breakpoints */
    check_error(dos_session_watch(&session, STR_LIT("xyz"), STR_LIT("write"), &id, &error),
                &error, "xyz: use um simbolo, um endereco (0xB8000) ou SSSS:OOOO");
    CHECK(dos_session_next_instruction(&session, &stop, &error));
    CHECK(strcmp(stop.reason, "watchpoint-trigger") == 0 && stop.has_watch);
    CHECK(str_starts_with(stop.watch.text, STR_LIT("0x8120 (0800:0120, 1 bytes): 00h -> 07h; "
                                                   "escreveu: 0800:0106 (mov byte")));

    CHECK(dos_session_reverse_continue(&session, &stop, &error));
    CHECK(strcmp(stop.reason, "watchpoint-trigger") == 0 && stop.is_reverse);
    CHECK_STR(stop.meaning,
              STR_LIT("0x8120: a ultima escrita foi aqui (0800:0106), antes de executar"));
    CHECK(stop.address == START + 6);

    Str value;
    CHECK(dos_session_evaluate(&session, arena, STR_LIT(" $AX "), &value, &error));
    CHECK_STR(value, STR_LIT("0x1235"));
    CHECK(dos_session_evaluate(&session, arena, STR_LIT("al"), &value, &error));
    CHECK_STR(value, STR_LIT("0x35"));
    CHECK(dos_session_evaluate(&session, arena, STR_LIT("pc"), &value, &error));
    CHECK_STR(value, STR_LIT("0x8106"));
    CHECK(dos_session_evaluate(&session, arena, STR_LIT("0x1_0"), &value, &error));
    CHECK_STR(value, STR_LIT("16"));
    check_error(dos_session_evaluate(&session, arena, STR_LIT("010"), &value, &error), &error,
                "expressao nao suportada na depuracao de DOS: 010");

    dos_session_watch_delete(&session, watch_id);
    CHECK(dos_session_continue(&session, &stop, &error));
    CHECK(strcmp(stop.reason, "exited-normally") == 0 && stop.exit_code == 0);
    check_error(dos_session_continue(&session, &stop, &error), &error,
                "o programa terminou; use Executar para reiniciar");
    check_error(dos_session_reverse_step_instruction(&session, &stop, &error), &error,
                "o programa terminou; o historico so vale enquanto ele esta parado");
    dos_session_close(&session);
    dos_session_free(&session);
}

static void test_fault_is_explained(Arena *arena) {
    Error error;
    Str program = write_program(arena, "divide.com", DIVIDE, sizeof DIVIDE);
    CHECK(dos_session_init(&session, program, STR_LIT(""), STR_LIT(""), nullptr, STR_LIT(""),
                           false, &error));
    DosStop stop;
    CHECK(dos_session_start(&session, &stop, &error));
    CHECK(dos_session_continue(&session, &stop, &error));
    CHECK(strcmp(stop.reason, "signal-received") == 0 && strcmp(stop.signal, "SIGFPE") == 0);
    CHECK(strcmp(stop.fault_kind, "divide") == 0);
    DosExplanation explanation;
    CHECK(dos_session_explain(&session, arena, &explanation, &error));
    CHECK_STR(explanation.cause, STR_LIT("divide"));
    CHECK(str_starts_with(explanation.text,
                          STR_LIT("O programa parou em 0800:0102 (0800:0102): div bl\n")));
    CHECK(str_ends_with(explanation.text, STR_LIT("tambem gera o INT 0.")));
    int count;
    const char *const *names = dos_session_register_names(&session, &count);
    CHECK(count == 14 && strcmp(names[0], "ax") == 0);
    dos_session_close(&session);
    dos_session_free(&session);
}

int main(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    test_missing_program();
    test_breakpoints_steps_and_watches(&arena);
    test_fault_is_explained(&arena);
    arena_free(&arena);
    return check_exit_code();
}
