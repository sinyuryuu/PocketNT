// GetLastInputInfo: how long the user has been away. Messengers ask it, and stop sending and getting messages when nobody has been
// there for long. Every kind of input counts, and the time is never ahead of GetTickCount's: that would be 49 days ago.
#include <windows.h>
#include <cstdio>

static DWORD last() {
    LASTINPUTINFO i{sizeof i, 0};
    if (!GetLastInputInfo(&i)) printf("GetLastInputInfo: error %lu\n", GetLastError());
    return i.dwTime;
}

static void key(WORD vk, WORD scan, DWORD flags) {
    INPUT i{};
    i.type = INPUT_KEYBOARD;
    i.ki.wVk = vk, i.ki.wScan = scan, i.ki.dwFlags = flags;
    SendInput(1, &i, sizeof i);
}

static void mouse(DWORD flags, LONG x, DWORD data) {
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = flags, i.mi.dx = x, i.mi.mouseData = data;
    SendInput(1, &i, sizeof i);
}

template <class F> static void after(const char* what, F input) {
    Sleep(400);
    const DWORD quiet = GetTickCount() - last();
    input();
    const DWORD then = GetTickCount() - last();
    printf("%s: %s, then %s\n", what, quiet >= 300 ? "nobody there" : "somebody there", then < 200 ? "somebody there" : "nobody there");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    printf("since the start: %s\n", last() ? "somebody was there" : "never anybody");
    after("a key", [] { key(VK_F24, 0, 0), key(VK_F24, 0, KEYEVENTF_KEYUP); });
    after("a character", [] { key(0, 'a', KEYEVENTF_UNICODE), key(0, 'a', KEYEVENTF_UNICODE | KEYEVENTF_KEYUP); });
    after("the mouse", [] { mouse(MOUSEEVENTF_MOVE, 1, 0); });
    after("the wheel", [] { mouse(MOUSEEVENTF_WHEEL, 0, WHEEL_DELTA); });
    int ahead = 0;
    for (int n = 0; n < 500; ++n) {
        mouse(MOUSEEVENTF_MOVE, n & 1 ? 1 : -1, 0);
        const DWORD at = last();
        ahead += static_cast<LONG>(GetTickCount() - at) < 0;
        if (n % 10 == 0) Sleep(1);
    }
    printf("ahead of the time: %d of 500\n", ahead);
}
