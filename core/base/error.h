/*
 * base/error.h — the message a failing function leaves for its caller.
 *
 * Every function that can fail for a reason outside the program (a missing file, invalid
 * JSON, a process that did not start) returns bool and takes an `Error *` as its last
 * parameter. On failure it writes a message here and returns false; the caller either passes
 * the failure up, adds context with error_prefix, or shows the message. Error holds a fixed
 * buffer, so reporting a failure never allocates.
 */
#pragma once

#include <stddef.h>

constexpr size_t ERROR_MESSAGE_CAPACITY = 512;

typedef struct {
    char message[ERROR_MESSAGE_CAPACITY];
} Error;

/* Replaces the message, printf style. Messages longer than the buffer are cut. */
[[gnu::format(gnu_printf, 2, 3)]]
void error_set(Error *error, const char *format, ...);

/* Puts context in front of the current message: "reading a.toml: line 3: ...". */
[[gnu::format(gnu_printf, 2, 3)]]
void error_prefix(Error *error, const char *format, ...);
