// When the messages of SetTimer come: Windows counts ticks of its clock, 64 a second, also for a program that has asked for a finer one.
// The numbers are ticks from one message to the next, and are what Windows 11 does.
#define UNICODE
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

static double now() {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) * 64 / double(f.QuadPart);
}

static void next(UINT_PTR id) {
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) && !(m.message == WM_TIMER && m.wParam == id)) {}
}

static void all(const char* name, HWND w) {
    printf("%s:", name);
    for (UINT ms : {1, 10, 15, 16, 20, 31, 32, 50, 100}) {
        const UINT_PTR id = w ? 7 : SetTimer(nullptr, 0, ms, nullptr);
        if (w) SetTimer(w, id, ms, nullptr);
        next(id);
        // The one in the middle of seven: a busy machine makes some of them longer.
        double apart[7], last = now();
        for (double& a : apart) {
            next(id);
            const double t = now();
            a = t - last, last = t;
        }
        KillTimer(w, id);
        std::sort(apart, apart + 7);
        const double is = std::round(apart[3]);
        if (std::fabs(apart[3] - is) < 0.2) printf(" %.0f", is);
        else printf(" (%.2f)", apart[3]);
    }
    printf("\n");
}

int main() {
    HWND w = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr, nullptr, nullptr);
    all("a window", w);
    all("a thread", nullptr);
    timeBeginPeriod(1);
    all("a window, timeBeginPeriod(1)", w);
    timeEndPeriod(1);
}
