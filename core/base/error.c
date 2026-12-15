/*
 * base/error.c — formatting of error messages into the fixed buffer of Error.
 */
#include "base/error.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void error_set(Error *error, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(error->message, sizeof error->message, format, arguments);
    va_end(arguments);
}

void error_prefix(Error *error, const char *format, ...) {
    char context[ERROR_MESSAGE_CAPACITY];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(context, sizeof context, format, arguments);
    va_end(arguments);

    /* Joined in a buffer big enough for both, then cut to fit, as the header promises. */
    char joined[2 * ERROR_MESSAGE_CAPACITY + 2];
    snprintf(joined, sizeof joined, "%s: %s", context, error->message);
    size_t length = strlen(joined);
    if (length >= sizeof error->message) {
        length = sizeof error->message - 1;
    }
    memcpy(error->message, joined, length);
    error->message[length] = '\0';
}
