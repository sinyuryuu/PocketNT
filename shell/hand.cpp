#include "hand.hpp"
#include "ui.hpp"
#include <ole2.h>
#include <shellapi.h>
#include <initializer_list>
#include <string>

namespace hand {

static HWND g_window;
static bool g_over, g_told;
static ULONGLONG g_since;

static void tell(int number, bool files) { g_told = ui::to_android(L"handed", (std::to_wstring(number) + (files ? L"" : L" 0")).c_str()); }

// A program that drags something by OLE has the mouse for a window of this class. Its other windows need not be in front.
static bool dragging() {
    for (HWND in : {HWND_MESSAGE, static_cast<HWND>(nullptr)})
        for (HWND w = nullptr; (w = FindWindowExW(in, w, L"CLIPBRDWNDCLASS", nullptr));) {
            GUITHREADINFO t{};
            t.cbSize = sizeof t;
            if (GetGUIThreadInfo(GetWindowThreadProcessId(w, nullptr), &t) && t.hwndCapture == w) return true;
        }
    return false;
}

static std::wstring files_of(IDataObject *data) {
    FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM m{};
    std::wstring all;
    if (FAILED(data->GetData(&f, &m))) return all;
    HDROP drop = static_cast<HDROP>(m.hGlobal);
    const UINT n = DragQueryFileW(drop, ~0u, nullptr, 0);
    for (UINT i = 0; i < n; ++i) {
        std::wstring path(DragQueryFileW(drop, i, nullptr, 0), L'\0');
        DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size()) + 1);
        const DWORD a = GetFileAttributesW(path.c_str());
        if (a == INVALID_FILE_ATTRIBUTES) continue;
        all += (a & FILE_ATTRIBUTE_DIRECTORY ? L"D " : L"F ") + path + L"\n";
    }
    ReleaseStgMedium(&m);
    return all;
}

// The program is told that nothing was taken: what becomes of the files is the business of whoever gets them outside, and here they stay.
struct Target : IDropTarget {
    int number;
    const wchar_t *list;
    Target(int n, const wchar_t *l) : number(n), list(l) {}

    // Lives on the stack as long as its window.
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        const bool ours = id == IID_IUnknown || id == IID_IDropTarget;
        *out = ours ? this : nullptr;
        return ours ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject *data, DWORD, POINTL, DWORD *effect) override {
        *effect = DROPEFFECT_NONE;
        if (g_told || g_over) return S_OK;
        const std::wstring files = files_of(data);
        if (files.empty()) return g_over = true, S_OK;
        HANDLE h = CreateFileW(list, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD size = static_cast<DWORD>(files.size() * sizeof(wchar_t)), done = 0;
        const bool kept = h != INVALID_HANDLE_VALUE && WriteFile(h, files.data(), size, &done, nullptr) && done == size;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        if (!kept) return DeleteFileW(list), g_over = true, S_OK;
        // The button goes up now, for Windows. Wherever the pointer is then, they are not to fall on something: that would move them there.
        SetWindowPos(g_window, HWND_TOPMOST, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), SWP_NOACTIVATE | SWP_SHOWWINDOW);
        g_since = GetTickCount64();
        tell(number, true);
        if (!g_told) DeleteFileW(list), g_over = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD *effect) override { return *effect = DROPEFFECT_NONE, S_OK; }
    HRESULT STDMETHODCALLTYPE DragLeave() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject *, DWORD, POINTL, DWORD *effect) override { return *effect = DROPEFFECT_NONE, S_OK; }
};

int run(int number, const wchar_t *list) {
    SetProcessDPIAware();
    if (!dragging() || FAILED(OleInitialize(nullptr))) return tell(number, false), 1;
    WNDCLASSW c{};
    c.lpfnWndProc = DefWindowProcW, c.hInstance = GetModuleHandleW(nullptr), c.lpszClassName = L"PntHand";
    RegisterClassW(&c);
    // Under the pointer at the edge, where it stays as long as it is outside. Nobody sees it.
    const int size = 48;
    HWND w = g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"PntHand", L"", WS_POPUP, 0, 0, size, size, nullptr, nullptr, c.hInstance, nullptr);
    SetLayeredWindowAttributes(w, 0, 1, LWA_ALPHA);
    Target target(number, list);
    RegisterDragDrop(w, &target);
    while (!g_over && dragging()) {
        POINT at;
        GetCursorPos(&at);
        if (g_told) {  // the display deletes the list; if it does not take them, the program goes on here
            if (GetTickCount64() - g_since > (GetFileAttributesW(list) == INVALID_FILE_ATTRIBUTES ? 500u : 3000u)) break;
        } else if (at.x > 0 && at.y > 0 && at.x < GetSystemMetrics(SM_CXSCREEN) - 1 && at.y < GetSystemMetrics(SM_CYSCREEN) - 1) break;  // it is back
        else SetWindowPos(w, HWND_TOPMOST, at.x - size / 2, at.y - size / 2, size, size, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
    }
    if (!g_told) tell(number, false);
    RevokeDragDrop(w);
    DestroyWindow(w);
    OleUninitialize();
    return 0;
}

}  // namespace hand
