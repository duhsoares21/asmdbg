/*
 * tests/test_analysis_project.c — settings read from TOML text, the calling convention of a
 * call, and [suppress] matching.
 */
#include "analysis/project.h"
#include "analysis/suppress.h"
#include "base/toml.h"
#include "tests/check.h"

static bool read_project(Arena *arena, const char *toml, Project *project, Error *error) {
    Value *settings;
    if (!toml_parse(arena, str_from_cstr(toml), &settings, error)) {
        return false;
    }
    return project_from_value(arena, settings, str_from_cstr(TEST_TEMP_DIR), project, error);
}

static void test_abi_of_calls(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Error error;
    Project project;
    CHECK(read_project(&arena,
                       "default_abi = \"win64\"\n"
                       "[[abi_rule]]\nmatch = \"*_sysv\"\nabi = \"sysv\"\n"
                       "[[abi_rule]]\nmatch = \"main\"\nabi = \"win64\"\n",
                       &project, &error));
    CHECK(project_abi_of(&project, STR_LIT("SDL_Init"), false) == &ABI_WIN64);
    CHECK(project_abi_of(&project, STR_LIT("SDL_Init_sysv"), false) == &ABI_SYSV);
    CHECK(project_abi_of(&project, STR_LIT("Update"), true) == &ABI_SYSV);
    CHECK(project_abi_of(&project, STR_LIT("main"), true) == &ABI_WIN64);
    CHECK(project_abi_of(&project, STR_LIT(""), false) == &ABI_WIN64);
    CHECK_STR(project_nasm_format(&project), STR_LIT("win64"));
    arena_free(&arena);
}

static Finding *finding_at(Arena *arena, const char *id, const char *file, int line,
                           const char *function, const char *subject) {
    FindingLocation place = { str_from_cstr(file), line };
    Finding *finding = finding_new(arena, id, place, STR_LIT("m"), str_from_cstr(function));
    finding->subject = str_from_cstr(subject);
    return finding;
}

static void test_suppress(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Error error;
    Project project;
    CHECK(read_project(&arena,
                       "[suppress]\n"
                       "\"src/*.asm:12\" = \"MEM004\"\n"
                       "\"src/a.asm:Update\" = \"STK001, STK002\"\n"
                       "\"src/a.asm:rdi\" = \"ABI001\"\n"
                       "\"*:*\" = \"HYG008\"\n",
                       &project, &error));
    CHECK(suppress_validate(&project, &error));

    CHECK_STR(suppress_key_for(&project, finding_at(&arena, "MEM004", "src/b.asm", 12, "", "")),
              STR_LIT("src/*.asm:12"));
    CHECK(suppress_key_for(&project, finding_at(&arena, "MEM004", "src/b.asm", 13, "", ""))
          .length == 0);
    CHECK_STR(suppress_key_for(&project,
                               finding_at(&arena, "STK002", "src/a.asm", 5, "Update", "")),
              STR_LIT("src/a.asm:Update"));
    CHECK_STR(suppress_key_for(&project,
                               finding_at(&arena, "ABI001", "src/a.asm", 9, "Draw", "rsi,rdi")),
              STR_LIT("src/a.asm:rdi"));
    CHECK_STR(suppress_key_for(&project,
                               finding_at(&arena, "HYG008", "wrapper/w.c", 3, "", "f")),
              STR_LIT("*:*"));

    CHECK(read_project(&arena, "[suppress]\n\"a.asm\" = \"MEM004\"\n", &project, &error));
    CHECK(!suppress_validate(&project, &error));
    CHECK_STR(str_from_cstr(error.message),
              STR_LIT("[suppress] chave invalida 'a.asm': use \"arquivo:alvo\""));
    CHECK(read_project(&arena, "[suppress]\n\"a.asm:*\" = \"ZZZ1, MEM004, AAA2\"\n", &project,
                       &error));
    CHECK(!suppress_validate(&project, &error));
    CHECK_STR(str_from_cstr(error.message),
              STR_LIT("[suppress] 'a.asm:*': ID desconhecido ['AAA2', 'ZZZ1']"));
    arena_free(&arena);
}

int main(void) {
    test_abi_of_calls();
    test_suppress();
    return check_exit_code();
}
