/*
 * base/clock.h — elapsed time, waiting, and the local date and time.
 *
 * The DOS machine keeps a virtual clock for the emulated program (the PIT timer, the BIOS
 * tick count) that advances with real time while the program runs; the DOS and BIOS date
 * functions report the host's local time.
 */
#pragma once

#include <stdint.h>

/* Seconds since an arbitrary fixed point, never going backwards; for measuring intervals. */
double clock_seconds(void);

/* The counter behind clock_seconds, the same in every process (QueryPerformanceCounter). */
uint64_t clock_counter(void);

/* Blocks the calling thread for about `seconds`. */
void clock_sleep(double seconds);

typedef struct {
    int year;
    int month;          /* 1-12 */
    int day;            /* 1-31 */
    int weekday;        /* 0 = Sunday, as DOS counts */
    int hour;
    int minute;
    int second;
    int millisecond;
} ClockTime;

ClockTime clock_local_time(void);

/* Seconds since 1970-01-01 00:00 UTC, by the computer's date. */
int64_t clock_unix_time(void);

/* The local date and time of a moment given in those seconds. */
ClockTime clock_local_from_unix(int64_t seconds);
