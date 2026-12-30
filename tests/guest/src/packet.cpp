// Characters without a key (KEYEVENTF_UNICODE, and what Android's keyboard types): the key VK_PACKET, and its character by TranslateMessage.
#include <windows.h>
#include <stdio.h>

static void send(wchar_t ch, DWORD flags) {
    INPUT i{};
    i.type = INPUT_KEYBOARD;
    i.ki.wScan = ch, i.ki.dwFlags = KEYEVENTF_UNICODE | flags;
    SendInput(1, &i, sizeof i);
}

static void read(bool translate) {
    MSG m;
    while (PeekMessageW(&m, nullptr, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE) && PeekMessageW(&m, nullptr, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE)) {
        BYTE keys[256]{};
        wchar_t text[4]{};
        const int n = m.message == WM_KEYDOWN ? ToUnicode(static_cast<UINT>(m.wParam), HIWORD(m.lParam) & 0xFF, keys, text, 4, 0) : 0;
        printf("  %x %llx %llx", m.message, static_cast<unsigned long long>(m.wParam), static_cast<unsigned long long>(static_cast<DWORD_PTR>(m.lParam)));
        if (n) printf(", stands for %x", text[0]);
        if (translate) printf(", translated: %d", TranslateMessage(&m));
        printf("\n");
        DispatchMessageW(&m);
    }
}

int main() {
    HWND w = CreateWindowExW(0, L"EDIT", L"", WS_POPUP | WS_VISIBLE, 0, 0, 200, 40, 0, 0, 0, 0);
    SetForegroundWindow(w);
    SetFocus(w);
    const wchar_t some[] = {'a', 0x4E2D, 0xE9}, face[] = {0xD83D, 0xDE00};
    for (wchar_t ch : some) send(ch, 0), send(ch, KEYEVENTF_KEYUP);
    read(true);
    printf("not translated\n");
    send(L'x', 0), send(L'x', KEYEVENTF_KEYUP);
    read(false);
    for (wchar_t ch : face) send(ch, 0), send(ch, KEYEVENTF_KEYUP);
    read(true);
    wchar_t text[20];
    GetWindowTextW(w, text, 20);
    printf("typed:");
    for (wchar_t* p = text; *p; ++p) printf(" %x", *p);
    printf("\n");
    return 0;
}
