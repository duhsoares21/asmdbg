/*
 * base/clock.c — the clock functions on the Windows API (QueryPerformanceCounter for
 * intervals, GetLocalTime for the date).
 */
#include "base/clock.h"

#include <windows.h>

double clock_seconds(void) {
    LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
}

uint64_t clock_counter(void) {
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (uint64_t)counter.QuadPart;
}

void clock_sleep(double seconds) {
    if (seconds > 0) {
        Sleep((DWORD)(seconds * 1000.0 + 0.5));
    }
}

ClockTime clock_local_time(void) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    return (ClockTime){
        .year = now.wYear,
        .month = now.wMonth,
        .day = now.wDay,
        .weekday = now.wDayOfWeek,
        .hour = now.wHour,
        .minute = now.wMinute,
        .second = now.wSecond,
        .millisecond = now.wMilliseconds,
    };
}
