/*
 * tests/test_nasm_directives.c — the directive scan on small sources written to a temporary
 * folder, and the tracing of `nasm -E` lines back to them (without running nasm).
 */
#include <string.h>

#include "base/file.h"
#include "nasm/directives.h"
#include "nasm/preprocess.h"
#include "tests/check.h"

static Str write_source(Arena *arena, const char *name, const char *text) {
    Str path = str_format(arena, "%s\\%s", TEST_TEMP_DIR, name);
    Error error;
    CHECK(file_write_all(path, str_from_cstr(text), &error));
    return file_full_path(arena, path);
}

static NasmDirectiveScan scan_source(Arena *arena, Str source, const char *define) {
    NasmUnit unit;
    nasm_unit_init(&unit, arena);
    unit.source = source;
    unit.cwd = str_from_cstr(TEST_TEMP_DIR);
    if (define != nullptr) {
        *(Str *)vec_push(&unit.defines) = str_from_cstr(define);
    }
    NasmDirectiveScan scan;
    Error error;
    CHECK(nasm_scan_directives(arena, &unit, &scan, &error));
    return scan;
}

static const NasmBranch *branch(const NasmDirectiveScan *scan, size_t index) {
    return vec_at(&scan->branches, index);
}

static void test_conditions(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    Str source = write_source(&arena, "cond.asm",
                              "%define LEVEL 2\n"           /* 1 */
                              "%if LEVEL > 1\n"             /* 2 */
                              "  mov eax, 1\n"              /* 3 */
                              "%elif LEVEL\n"               /* 4 */
                              "  mov eax, 2\n"              /* 5 */
                              "%else\n"                     /* 6 */
                              "  mov eax, 3\n"              /* 7 */
                              "%endif\n"                    /* 8 */
                              "%ifdef WIN32\n"              /* 9 */
                              "  nop\n"                     /* 10 */
                              "%endif\n"                    /* 11 */
                              "%ifenv HOME\n"               /* 12 */
                              "  nop\n"                     /* 13 */
                              "%endif\n");                  /* 14 */
    NasmDirectiveScan scan = scan_source(&arena, source, "WIN32");
    CHECK(scan.branches.count == 5);
    CHECK(branch(&scan, 0)->is_active == NASM_YES && branch(&scan, 0)->end == 4);
    CHECK(branch(&scan, 1)->is_active == NASM_NO);
    CHECK(branch(&scan, 2)->is_active == NASM_NO && branch(&scan, 2)->end == 8);
    CHECK(branch(&scan, 3)->is_active == NASM_YES);
    CHECK(branch(&scan, 4)->is_active == NASM_UNKNOWN);       /* %ifenv is not evaluated */
    CHECK(*(int *)vec_at(&branch(&scan, 2)->content, 0) == 7);
    const NasmDirective *elif = vec_at(&scan.directives, 2);
    CHECK_STR(elif->name, STR_LIT("elif"));
    CHECK(elif->is_active == NASM_YES && elif->branch == -1);
    arena_free(&arena);
}

static void test_macros_and_includes(void) {
    Arena arena;
    arena_init(&arena, 1 << 16);
    write_source(&arena, "lib.inc",
                 "%macro PRINT 1\n"                         /* 1 */
                 "  mov rcx, %1\n"                          /* 2 */
                 "  call puts\n"                            /* 3 */
                 "%endmacro\n");                            /* 4 */
    Str source = write_source(&arena, "main.asm",
                              "%include \"lib.inc\"\n"      /* 1 */
                              "%include \"missing.inc\"\n"  /* 2 */
                              "start: PRINT msg\n"          /* 3 */
                              "  PRINT msg ; again\n");     /* 4 */
    NasmDirectiveScan scan = scan_source(&arena, source, nullptr);
    CHECK(scan.files.count == 2);
    CHECK(scan.macros.count == 1);
    const NasmMacro *print = vec_at(&scan.macros, 0);
    CHECK_STR(print->name, STR_LIT("PRINT"));
    CHECK(print->end == 4);
    CHECK(scan.missing_includes.count == 1);
    CHECK(scan.invocations.count == 2);
    CHECK(((NasmPosition *)vec_at(&scan.invocations, 1))->line == 4);
    Str library = *(Str *)vec_at(&scan.files, 1);
    CHECK(nasm_macro_at(&scan, (NasmPosition){ library, 2 }) == print);
    CHECK(nasm_macro_at(&scan, (NasmPosition){ library, 4 }) == nullptr);

    /* The expansion is marked with the definition's lines; its site is the call. Two calls
       in a row: the marker going back into the body starts the second expansion. */
    Str output = str_format(&arena,
                            "%%line 3+1 main.asm\n"
                            "start:\n"
                            "%%line 2+1 lib.inc\n"
                            "  mov rcx, msg\n"
                            "  call puts\n"
                            "%%line 2+1 lib.inc\n"
                            "  mov rcx, msg\n"
                            "  call puts\n"
                            "%%line 5+1 main.asm\n");
    Vec lines = nasm_trace_lines(&arena, output, source, str_from_cstr(TEST_TEMP_DIR), &scan);
    CHECK(lines.count == 5);
    const NasmLine *first = vec_at(&lines, 1);
    const NasmLine *second = vec_at(&lines, 3);
    CHECK(first->position.line == 2 && nasm_same_file(first->position.file, library));
    CHECK(first->site.line == 3 && nasm_same_file(first->site.file, source));
    CHECK(first->is_expansion);
    CHECK(second->site.line == 4);
    arena_free(&arena);
}

int main(void) {
    test_conditions();
    test_macros_and_includes();
    return check_exit_code();
}
