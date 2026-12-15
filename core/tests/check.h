/*
 * tests/check.h — the small harness behind the core's C tests.
 *
 * Each test program is a main() that calls its test functions one after another. CHECK
 * records a failed condition with its file, line and text and carries on, so a single run
 * lists every failure; CHECK_STR also prints both strings. main ends with
 * `return check_exit_code();`, and CTest takes a non-zero exit as a failed test.
 *
 * CHECK and CHECK_STR are macros because only a macro can capture the expression's text
 * and the line where it was written.
 */
#pragma once

#include <stdio.h>

#include "base/str.h"

static int check_failures = 0;

static inline void check_report(bool passed, const char *expression, const char *file, int line) {
    if (!passed) {
        fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, expression);
        check_failures++;
    }
}

static inline void check_report_str(Str actual, Str expected, const char *expression,
                                    const char *file, int line) {
    if (!str_equal(actual, expected)) {
        fprintf(stderr, "%s:%d: CHECK_STR failed: %s\n    actual:   \"%.*s\"\n    expected: \"%.*s\"\n",
                file, line, expression, STR_PRINT(actual), STR_PRINT(expected));
        check_failures++;
    }
}

static inline int check_exit_code(void) {
    if (check_failures > 0) {
        fprintf(stderr, "%d check(s) failed\n", check_failures);
        return 1;
    }
    return 0;
}

#define CHECK(condition) check_report((condition), #condition, __FILE__, __LINE__)
#define CHECK_STR(actual, expected) \
    check_report_str((actual), (expected), #actual, __FILE__, __LINE__)
