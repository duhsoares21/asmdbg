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

/* Between 1601-01-01, where FILETIME starts counting, and 1970-01-01. */
constexpr int64_t SECONDS_1601_TO_1970 = 11644473600;
constexpr int64_t FILETIME_PER_SECOND = 10000000;

static ClockTime from_system_time(SYSTEMTIME now) {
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

ClockTime clock_local_time(void) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    return from_system_time(now);
}

int64_t clock_unix_time(void) {
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    int64_t ticks = (int64_t)((uint64_t)now.dwHighDateTime << 32 | now.dwLowDateTime);
    return ticks / FILETIME_PER_SECOND - SECONDS_1601_TO_1970;
}

ClockTime clock_local_from_unix(int64_t seconds) {
    uint64_t ticks = (uint64_t)((seconds + SECONDS_1601_TO_1970) * FILETIME_PER_SECOND);
    FILETIME moment = { .dwLowDateTime = (DWORD)ticks, .dwHighDateTime = (DWORD)(ticks >> 32) };
    SYSTEMTIME utc = { 0 };
    SYSTEMTIME local = { 0 };
    FileTimeToSystemTime(&moment, &utc);
    SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
    return from_system_time(local);
}
