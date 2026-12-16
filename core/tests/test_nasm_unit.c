/*
 * tests/test_nasm_unit.c — nasm command lines, compile_commands.json and the units of a
 * project. The cases are those of tests/test_frontend.py.
 */
#include "base/file.h"
#include "nasm/unit.h"
#include "tests/check.h"

static Str at(const Vec *strings, size_t index) {
    return *(Str *)vec_at(strings, index);
}

static void test_split_command(void) {
    Arena arena;
    arena_init(&arena, 1 << 12);
    Vec argv = nasm_split_command(
        &arena, STR_LIT("C:\\PROGRA~1\\NASM\\nasm.exe -I\"C:/a b/inc\" \"-IC:/x y/includes/\" "
                        "-DWIN32 -f win64 -o CMakeFiles\\o.obj \"C:\\Users\\e\\a b\\src\\main.asm\""));
    CHECK(argv.count == 9);
    CHECK_STR(at(&argv, 0), STR_LIT("C:\\PROGRA~1\\NASM\\nasm.exe"));
    CHECK_STR(at(&argv, 1), STR_LIT("-IC:/a b/inc"));
    CHECK_STR(at(&argv, 2), STR_LIT("-IC:/x y/includes/"));
    CHECK_STR(at(&argv, 7), STR_LIT("CMakeFiles\\o.obj"));
    CHECK_STR(at(&argv, 8), STR_LIT("C:\\Users\\e\\a b\\src\\main.asm"));
    NasmCommandFlags flags = nasm_parse_command(&arena, &argv);
    CHECK_STR(flags.format, STR_LIT("win64"));
    CHECK(flags.defines.count == 1 && flags.include_dirs.count == 2);

    /* Backslashes before a quote: pairs become one, an odd one escapes the quote. */
    argv = nasm_split_command(&arena, STR_LIT("a \"b\\\"c\" d\\\\\"e f\""));
    CHECK(argv.count == 3);
    CHECK_STR(at(&argv, 1), STR_LIT("b\"c"));
    CHECK_STR(at(&argv, 2), STR_LIT("d\\e f"));
    arena_free(&arena);
}

static Vec strings(Arena *arena, const char *const *items, size_t count) {
    Vec out;
    vec_init(&out, arena, sizeof(Str));
    for (size_t i = 0; i < count; i++) {
        *(Str *)vec_push(&out) = str_from_cstr(items[i]);
    }
    return out;
}

static void test_parse_command(void) {
    Arena arena;
    arena_init(&arena, 1 << 12);
    const char *const separate[] = { "nasm", "-I", "inc/", "-D", "X=1", "-felf64", "a.asm" };
    Vec argv = strings(&arena, separate, 7);
    NasmCommandFlags flags = nasm_parse_command(&arena, &argv);
    CHECK_STR(flags.format, STR_LIT("elf64"));
    CHECK_STR(at(&flags.defines, 0), STR_LIT("X=1"));
    CHECK_STR(at(&flags.include_dirs, 0), STR_LIT("inc/"));
    CHECK(flags.build_flags.count == 0);

    const char *const build[] = { "nasm", "-g", "-F", "cv8", "-Ox", "-fwin64", "-Iinc/", "a.asm" };
    argv = strings(&arena, build, 8);
    flags = nasm_parse_command(&arena, &argv);
    CHECK(flags.build_flags.count == 3);
    CHECK_STR(at(&flags.build_flags, 1), STR_LIT("-Fcv8"));
    CHECK_STR(at(&flags.build_flags, 2), STR_LIT("-Ox"));
    CHECK_STR(flags.format, STR_LIT("win64"));
    arena_free(&arena);
}

static void test_compile_commands_and_project(void) {
    Arena arena;
    arena_init(&arena, 1 << 14);
    Str folder = str_from_cstr(TEST_TEMP_DIR);
    Error error;
    Str source = file_join(&arena, folder, STR_LIT("unit_a.asm"));
    CHECK(file_write_all(source, STR_LIT("ret\n"), &error));
    Str json = str_format(&arena,
                          "[{\"directory\": \"%.*s\", \"file\": \"unit_a.asm\","
                          " \"arguments\": [\"nasm\", \"-DWIN32\", \"-Iinc/\", \"-f\", \"win64\"]},"
                          " {\"directory\": \"%.*s\", \"file\": \"w.c\", \"command\": \"gcc -c w.c\"}]",
                          STR_PRINT(folder), STR_PRINT(folder));
    for (size_t i = 0; i < json.length; i++) {
        if (json.data[i] == '\\') {
            ((char *)json.data)[i] = '/';
        }
    }
    CHECK(file_write_all(file_join(&arena, folder, STR_LIT("compile_commands.json")), json,
                         &error));
    Vec units;
    CHECK(nasm_read_compile_commands(&arena, folder, &units, &error));
    CHECK(units.count == 1);
    const NasmUnit *unit = vec_at(&units, 0);
    CHECK(file_same_path(unit->source, file_full_path(&arena, source)));
    CHECK(unit->origin == NASM_UNIT_FROM_COMPILE_COMMANDS);
    Vec arguments = nasm_unit_arguments(&arena, unit);
    CHECK(arguments.count == 4);
    CHECK_STR(at(&arguments, 3), STR_LIT("-Iinc/"));

    /* The settings add a define and a source already listed by the build, and one more. */
    const char *const defines[] = { "WIN32", "DEBUG" };
    const char *const sources[] = { "unit_a.asm", "unit_b.asm" };
    NasmProjectSources project = {
        .root = folder, .format = STR_LIT("elf64"), .toolchain_nasm = STR_LIT("C:\\tools\\nasm.exe"),
        .defines = strings(&arena, defines, 2), .sources = strings(&arena, sources, 2),
        .build_dir = folder,
    };
    vec_init(&project.include_dirs, &arena, sizeof(Str));
    vec_init(&project.nasm_flags, &arena, sizeof(Str));
    *(Str *)vec_at(&project.sources, 0) = source;
    *(Str *)vec_at(&project.sources, 1) = file_join(&arena, folder, STR_LIT("unit_b.asm"));
    CHECK(nasm_load_units(&arena, &project, &units, &error));
    CHECK(units.count == 2);
    unit = vec_at(&units, 0);
    CHECK(unit->defines.count == 2);                         /* WIN32 is not repeated */
    unit = vec_at(&units, 1);
    CHECK(unit->origin == NASM_UNIT_FROM_CONFIG);
    CHECK_STR(unit->format, STR_LIT("elf64"));
    CHECK_STR(unit->cwd, folder);

    project.build_dir = (Str){ 0 };
    project.sources.count = 0;
    CHECK(!nasm_load_units(&arena, &project, &units, &error));
    project.allows_no_units = true;                         /* a project only in C */
    CHECK(nasm_load_units(&arena, &project, &units, &error));
    CHECK(units.count == 0);
    arena_free(&arena);
}

int main(void) {
    test_split_command();
    test_parse_command();
    test_compile_commands_and_project();
    return check_exit_code();
}
