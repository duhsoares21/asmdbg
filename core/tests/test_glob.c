/*
 * tests/test_glob.c — fnmatch-style matching, file patterns, path order, relative paths.
 *
 * TEST_TEMP_DIR is the build folder of the tests, set by tests/CMakeLists.txt.
 */
#include "base/file.h"
#include "base/glob.h"
#include "tests/check.h"

static bool match(const char *pattern, const char *text) {
    return glob_match(str_from_cstr(pattern), str_from_cstr(text), false);
}

static void test_match(void) {
    CHECK(match("*_sysv", "SDL_Init_sysv"));
    CHECK(!match("*_sysv", "SDL_Init_sysv2"));
    CHECK(match("main", "main"));
    CHECK(!match("main", "Main"));
    CHECK(glob_match(STR_LIT("main"), STR_LIT("MAIN"), true));
    CHECK(match("*", ""));
    CHECK(match("a*b*c", "aXbYbZc"));
    CHECK(!match("a*b*c", "aXbYbZ"));
    CHECK(match("?x", "ax"));
    CHECK(!match("?x", "x"));
    CHECK(match("*game.asm:*", "bad/game.asm:edi"));    /* '*' crosses slashes */
    CHECK(match("[ab]1", "b1"));
    CHECK(!match("[!ab]1", "b1"));
    CHECK(match("[a-c]", "b"));
    CHECK(match("[]]", "]"));
    CHECK(match("[", "["));                              /* no ']': an ordinary character */
    CHECK(match("x[", "x["));
    CHECK(match("../_shared/*", "../_shared/wrapper_sysv.c"));
}

static void test_files(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Error error;
    Str root = str_format(&arena, "%s/glob_test", TEST_TEMP_DIR);
    file_remove_temp_folder(str_format(&arena, "%.*s/src/deep", STR_PRINT(root)));
    file_remove_temp_folder(str_format(&arena, "%.*s/src", STR_PRINT(root)));
    file_remove_temp_folder(root);
    CHECK(!file_is_folder(root));

    Str names[] = { STR_LIT("src/b.asm"), STR_LIT("src/A.ASM"), STR_LIT("src/c.inc"),
                    STR_LIT("src/deep/d.asm") };
    CHECK(file_make_folder(root, &error));
    CHECK(file_make_folder(str_format(&arena, "%.*s/src", STR_PRINT(root)), &error));
    CHECK(file_make_folder(str_format(&arena, "%.*s/src/deep", STR_PRINT(root)), &error));
    for (size_t i = 0; i < 4; i++) {
        CHECK(file_write_all(file_join(&arena, root, names[i]), STR_LIT(""), &error));
    }

    Vec found = glob_files(&arena, root, STR_LIT("src/*.asm"));
    glob_sort_paths(&found);
    CHECK(found.count == 2);
    CHECK(str_ends_with(*(Str *)vec_at(&found, 0), STR_LIT("A.ASM")));
    CHECK(str_ends_with(*(Str *)vec_at(&found, 1), STR_LIT("b.asm")));

    found = glob_files(&arena, root, STR_LIT("**/*.asm"));
    CHECK(found.count == 3);
    found = glob_files(&arena, root, STR_LIT("nothing/*.asm"));
    CHECK(found.count == 0);

    Str relative = file_relative_path(&arena, file_join(&arena, root, STR_LIT("src/deep/d.asm")),
                                      str_format(&arena, "%.*s/SRC/other", STR_PRINT(root)));
    CHECK_STR(relative, STR_LIT("..\\deep\\d.asm"));
    CHECK_STR(file_relative_path(&arena, root, root), STR_LIT("."));
    arena_free(&arena);
}

static void test_sort(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Vec paths;
    vec_init(&paths, &arena, sizeof(Str));
    *(Str *)vec_push(&paths) = STR_LIT("C:\\a-c");
    *(Str *)vec_push(&paths) = STR_LIT("C:\\B");
    *(Str *)vec_push(&paths) = STR_LIT("C:\\a\\b");
    glob_sort_paths(&paths);
    CHECK_STR(*(Str *)vec_at(&paths, 0), STR_LIT("C:\\a\\b"));
    CHECK_STR(*(Str *)vec_at(&paths, 1), STR_LIT("C:\\a-c"));
    CHECK_STR(*(Str *)vec_at(&paths, 2), STR_LIT("C:\\B"));
    arena_free(&arena);
}

int main(void) {
    test_match();
    test_files();
    test_sort();
    return check_exit_code();
}
