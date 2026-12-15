/*
 * tests/test_file.c — whole-file write and read, with a non-ASCII file name.
 *
 * TEST_TEMP_DIR is the build folder of the tests, set by tests/CMakeLists.txt.
 */
#include "base/file.h"
#include "tests/check.h"

static void test_write_then_read(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Error error;
    Str path = str_format(&arena, "%s/arquivo de teste \xC3\xA9.txt", TEST_TEMP_DIR);
    Str contents = STR_LIT("line 1\r\nline 2\n\0binary\xFF");

    CHECK(file_write_all(path, contents, &error));
    CHECK(file_exists(path));
    Str read_back;
    CHECK(file_read_all(&arena, path, &read_back, &error));
    CHECK_STR(read_back, contents);

    CHECK(file_write_all(path, STR_LIT(""), &error));
    CHECK(file_read_all(&arena, path, &read_back, &error));
    CHECK(read_back.length == 0);
    arena_free(&arena);
}

static void test_missing_file(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Error error;
    Str path = str_format(&arena, "%s/does-not-exist.txt", TEST_TEMP_DIR);
    CHECK(!file_exists(path));
    CHECK(!file_exists(str_from_cstr(TEST_TEMP_DIR)));  /* a directory is not a file */

    Str text;
    CHECK(!file_read_all(&arena, path, &text, &error));
    Str message = str_from_cstr(error.message);
    CHECK(str_starts_with(message, str_format(&arena, "opening %.*s: ", STR_PRINT(path))));
    CHECK(str_ends_with(message, STR_LIT("(error 2)")));  /* ERROR_FILE_NOT_FOUND */
    arena_free(&arena);
}

int main(void) {
    test_write_then_read();
    test_missing_file();
    return check_exit_code();
}
