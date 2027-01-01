// A short wait of a driver for the host. Sleep(1) ends when Windows' clock ticks, which is up to 16 ms later: a picture's time.
#pragma once
#include <windows.h>

inline void wait_a_moment() {
    LARGE_INTEGER due;
    due.QuadPart = -10000;  // 1 ms
    HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, 2 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    if (!t || !SetWaitableTimer(t, &due, 0, nullptr, nullptr, FALSE) || WaitForSingleObject(t, 100) != WAIT_OBJECT_0) Sleep(1);
    if (t) CloseHandle(t);
}
