// The activation context that was active when a window was made is active again in its procedure.
#include <windows.h>

#include <cstdio>

static HANDLE g_context;
static ULONG_PTR g_cookie;
static bool g_leave;

static HANDLE active() {
    HANDLE h = nullptr;
    GetCurrentActCtx(&h);
    if (h) ReleaseActCtx(h);
    return h;
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_CREATE) {
        printf("created in the context: %d\n", active() == g_context);
        // A window's own procedure may leave the context that its maker has entered, as controls do.
        if (g_leave) printf("left: %d\n", DeactivateActCtx(0, g_cookie));
    }
    if (m == WM_APP) {
        printf("message %d: in the context %d\n", static_cast<int>(wp), active() == g_context);
    }
    return DefWindowProcW(w, m, wp, lp);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    static const char kManifest[] =
        "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">"
        "<assemblyIdentity type=\"win32\" name=\"PocketNT.Contexts\" version=\"1.0.0.0\"/><file name=\"pntctx.dll\"/></assembly>";
    HANDLE f = CreateFileW(L"C:\\t\\contexts.manifest", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n;
    WriteFile(f, kManifest, sizeof kManifest - 1, &n, nullptr);
    CloseHandle(f);
    ACTCTXW a{};
    a.cbSize = sizeof a;
    a.lpSource = L"C:\\t\\contexts.manifest";
    g_context = CreateActCtxW(&a);
    DeleteFileW(a.lpSource);
    printf("context: %d\n", g_context != INVALID_HANDLE_VALUE);

    WNDCLASSW k{};
    k.lpfnWndProc = proc;
    k.lpszClassName = L"contexts";
    RegisterClassW(&k);
    ActivateActCtx(g_context, &g_cookie);
    HWND first = CreateWindowW(L"contexts", L"", WS_POPUP, 0, 0, 9, 9, nullptr, nullptr, nullptr, nullptr);
    DeactivateActCtx(0, g_cookie);
    printf("outside: %d\n", active() == nullptr);
    SendMessageW(first, WM_APP, 1, 0);

    g_leave = true;
    ActivateActCtx(g_context, &g_cookie);
    HWND second = CreateWindowW(L"contexts", L"", WS_POPUP, 0, 0, 9, 9, nullptr, nullptr, nullptr, nullptr);
    printf("outside: %d\n", active() == nullptr);

    ReleaseActCtx(g_context);  // the windows still have it
    SendMessageW(first, WM_APP, 2, 0);
    PostMessageW(second, WM_APP, 3, 0);
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    DestroyWindow(first);
    SendMessageW(second, WM_APP, 4, 0);
    DestroyWindow(second);
    printf("done\n");
}
