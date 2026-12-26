/*
 * tests/test_file.c — whole-file write and read, with a non-ASCII file name, open files, and
 * removing a folder tree.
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

static void test_open_file_read_write_seek(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Str path = str_format(&arena, "%s/aberto.bin", TEST_TEMP_DIR);
    FileHandle file;
    FileProblem problem;

    CHECK(file_open(path, FILE_OPEN_CREATE, &file, &problem));
    CHECK(file_write(file, "abcdef", 6));
    uint64_t position = 0;
    CHECK(file_seek(file, 2, FILE_SEEK_FROM_START, &position) && position == 2);
    char buffer[8] = { 0 };
    size_t count = 0;
    CHECK(file_read(file, buffer, 3, &count) && count == 3);
    CHECK_STR(((Str){ buffer, count }), STR_LIT("cde"));
    CHECK(file_seek(file, -1, FILE_SEEK_FROM_CURRENT, &position) && position == 4);
    CHECK(file_truncate(file));
    CHECK(file_seek(file, 0, FILE_SEEK_FROM_END, &position) && position == 4);
    CHECK(!file_seek(file, -10, FILE_SEEK_FROM_START, &position));
    CHECK(file_read(file, buffer, sizeof buffer, &count) && count == 0);
    file_close(file);

    CHECK(file_open(path, FILE_OPEN_READ, &file, &problem));
    CHECK(!file_write(file, "x", 1));               /* opened for reading only */
    file_close(file);

    CHECK(file_delete(path, &problem));
    CHECK(!file_open(path, FILE_OPEN_READ, &file, &problem));
    CHECK(problem == FILE_PROBLEM_NOT_FOUND);
    CHECK(!file_delete(path, &problem) && problem == FILE_PROBLEM_NOT_FOUND);
    Str in_missing_folder = str_format(&arena, "%s/nao existe/x.bin", TEST_TEMP_DIR);
    CHECK(!file_open(in_missing_folder, FILE_OPEN_CREATE, &file, &problem));
    CHECK(problem == FILE_PROBLEM_PATH_NOT_FOUND);
    arena_free(&arena);
}

static void test_full_path(void) {
    Arena arena;
    arena_init(&arena, 4096);
    CHECK_STR(file_full_path(&arena, STR_LIT("C:\\prog\\src\\..\\.\\main.asm")),
              STR_LIT("C:\\prog\\main.asm"));
    CHECK_STR(file_full_path(&arena, STR_LIT("C:/prog/a b/x.asm")),
              STR_LIT("C:\\prog\\a b\\x.asm"));
    Str relative = file_full_path(&arena, STR_LIT("x.asm"));
    CHECK(relative.data[1] == ':' && str_ends_with(relative, STR_LIT("\\x.asm")));
    arena_free(&arena);
}

static void test_path_parts(void) {
    Arena arena;
    arena_init(&arena, 4096);
    CHECK(file_is_absolute(STR_LIT("C:\\prog")));
    CHECK(file_is_absolute(STR_LIT("c:/prog")));
    CHECK(file_is_absolute(STR_LIT("\\\\server\\share")));
    CHECK(!file_is_absolute(STR_LIT("src\\main.asm")));
    CHECK(!file_is_absolute(STR_LIT("C:main.asm")));
    CHECK_STR(file_name_of(STR_LIT("C:\\prog/src\\main.asm")), STR_LIT("main.asm"));
    CHECK_STR(file_name_of(STR_LIT("main.asm")), STR_LIT("main.asm"));
    CHECK_STR(file_folder_of(STR_LIT("C:\\prog/src\\main.asm")), STR_LIT("C:\\prog/src"));
    CHECK_STR(file_folder_of(STR_LIT("C:\\main.asm")), STR_LIT("C:\\"));
    CHECK_STR(file_folder_of(STR_LIT("main.asm")), STR_LIT(""));
    CHECK_STR(file_join(&arena, STR_LIT("C:\\prog"), STR_LIT("inc/a.inc")),
              STR_LIT("C:\\prog\\inc/a.inc"));
    CHECK_STR(file_join(&arena, STR_LIT("C:\\prog\\"), STR_LIT("a.inc")),
              STR_LIT("C:\\prog\\a.inc"));
    CHECK_STR(file_join(&arena, STR_LIT("C:\\prog"), STR_LIT("D:\\a.inc")),
              STR_LIT("D:\\a.inc"));
    CHECK(file_same_path(STR_LIT("C:/Prog/A.inc"), STR_LIT("c:\\prog\\a.INC")));
    CHECK(!file_same_path(STR_LIT("C:\\prog\\a.inc"), STR_LIT("C:\\prog\\b.inc")));
    CHECK(!file_same_path(STR_LIT("C:\\prog\\a.inc"), STR_LIT("C:\\prog\\a.inc2")));
    arena_free(&arena);
}

static void test_temp_folder(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Str first;
    Str second;
    Error error;
    CHECK(file_make_temp_folder(&arena, &first, &error));
    CHECK(file_make_temp_folder(&arena, &second, &error));
    CHECK(!str_equal(first, second));
    Str inside = file_join(&arena, first, STR_LIT("a.txt"));
    CHECK(file_write_all(inside, STR_LIT("x"), &error));
    file_remove_temp_folder(first);
    file_remove_temp_folder(second);
    CHECK(!file_exists(inside));
    CHECK(file_write_all(inside, STR_LIT("x"), &error) == false);     /* the folder is gone */
    arena_free(&arena);
}

static void test_remove_tree(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Error error;
    Str top = str_format(&arena, "%s\\tree com espaco", TEST_TEMP_DIR);
    Str deep = file_join(&arena, top, STR_LIT("a\\b"));
    CHECK(file_make_folders(deep, &error));
    CHECK(file_write_all(file_join(&arena, deep, STR_LIT("x.txt")), STR_LIT("x"), &error));
    CHECK(file_write_all(file_join(&arena, top, STR_LIT("y.txt")), STR_LIT("y"), &error));
    Str short_form = file_short_path(&arena, top);
    CHECK(short_form.length > 0);
    CHECK(file_is_folder(short_form));
    CHECK(file_remove_tree(top, &error));
    CHECK(!file_is_folder(top));
    CHECK(file_remove_tree(top, &error));            /* already gone: fine */
    CHECK(file_short_path(&arena, top).length == 0);

    /* deeper than the 260 characters of a normal path, as in npm's folders */
    Str level = str_format(&arena, "\\\\?\\%.*s", STR_PRINT(file_full_path(&arena, top)));
    for (int i = 0; i < 6; i++) {
        level = file_join(&arena, level, str_format(&arena, "%060d", i));
        CHECK(file_make_folders(level, &error));
    }
    CHECK(file_write_all(file_join(&arena, level, STR_LIT("x.txt")), STR_LIT("x"), &error));
    CHECK(file_remove_tree(top, &error));
    CHECK(!file_is_folder(top));
    arena_free(&arena);
}

int main(void) {
    test_write_then_read();
    test_missing_file();
    test_open_file_read_write_seek();
    test_full_path();
    test_path_parts();
    test_temp_folder();
    test_remove_tree();
    return check_exit_code();
}
