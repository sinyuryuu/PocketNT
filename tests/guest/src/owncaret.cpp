// A window over all of the screen that draws its caret itself, for scripts/test_app.sh. Its upper sixth is a text field:
// a click in the left half puts a caret there that blinks, one in the right half selects everything. Below there is
// only text. The pointer is the one for text everywhere.
#include <windows.h>

enum class Field { Out, Caret, All } state;
bool on;

LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    RECT r;
    GetClientRect(w, &r);
    const int line = r.bottom / 12, tall = r.bottom / 24;
    switch (m) {
    case WM_LBUTTONDOWN:
        state = HIWORD(lp) >= r.bottom / 6 ? Field::Out : LOWORD(lp) < r.right / 2 ? Field::Caret : Field::All;
        on = true;
        SetTimer(w, 1, 500, nullptr);
        InvalidateRect(w, nullptr, TRUE);
        return 0;
    case WM_TIMER:
        on = !on;
        if (state == Field::Caret) InvalidateRect(w, nullptr, TRUE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        SetBkMode(dc, TRANSPARENT);
        RECT field{0, 0, r.right, r.bottom / 6}, text{r.right / 4, line - tall / 2, r.right / 4 + 200, line + tall / 2};
        FillRect(dc, &r, (HBRUSH)GetStockObject(LTGRAY_BRUSH));
        FillRect(dc, &field, (HBRUSH)GetStockObject(WHITE_BRUSH));
        if (state == Field::All) {
            HBRUSH blue = CreateSolidBrush(RGB(0, 120, 215));
            FillRect(dc, &text, blue);
            DeleteObject(blue);
        }
        SetTextColor(dc, state == Field::All ? RGB(255, 255, 255) : 0);
        TextOutW(dc, text.left + 2, text.top + 2, L"a field, illustrated", 20);
        SetTextColor(dc, 0);
        TextOutW(dc, text.left, r.bottom / 4, L"ill illustrated plain text", 26);
        if (state == Field::Caret && on) {
            RECT caret{text.right + 4, text.top, text.right + 6, text.bottom};
            FillRect(dc, &caret, (HBRUSH)GetStockObject(BLACK_BRUSH));
        }
        EndPaint(w, &ps);
        return 0;
    }
    // Programs made with Flutter keep a caret all the time, for input methods that look for one: a dot, never shown.
    case WM_SETFOCUS: CreateCaret(w, nullptr, 1, 1); return 0;
    case WM_KILLFOCUS: DestroyCaret(); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int main() {
    SetProcessDPIAware();
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.lpszClassName = L"OwnCaret";
    c.hCursor = LoadCursorA(nullptr, IDC_IBEAM);
    RegisterClassW(&c);
    CreateWindowExW(WS_EX_APPWINDOW, L"OwnCaret", L"own caret", WS_POPUP | WS_VISIBLE, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), nullptr, nullptr, nullptr, nullptr);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) DispatchMessageW(&m);
}
