// OpenGL for programs that do not link with opengl32.dll: GDI loads it for the calls that ask for a pixel format, and frees it again. The format
// belongs to the window and has to stay.
#include <windows.h>
#include <stdio.h>

static void window(const char* name, bool load, bool keep) {
    HWND w = CreateWindowExW(0, L"late", L"", WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 64, 64, 0, 0, 0, 0);
    HDC dc = GetDC(w);
    HMODULE gl = load ? LoadLibraryW(L"opengl32.dll") : 0;
    PIXELFORMATDESCRIPTOR p = {sizeof p, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    const int format = ChoosePixelFormat(dc, &p);
    const BOOL set = SetPixelFormat(dc, format, &p);
    if (gl && !keep) FreeLibrary(gl);
    const int now = GetPixelFormat(dc);
    gl = LoadLibraryW(L"opengl32.dll");
    const auto create = (HGLRC(WINAPI*)(HDC))GetProcAddress(gl, "wglCreateContext");
    const auto use = (BOOL(WINAPI*)(HDC, HGLRC))GetProcAddress(gl, "wglMakeCurrent");
    const auto find = (PROC(WINAPI*)(LPCSTR))GetProcAddress(gl, "wglGetProcAddress");
    const auto drop = (BOOL(WINAPI*)(HGLRC))GetProcAddress(gl, "wglDeleteContext");
    SetLastError(0);
    HGLRC c = create(dc);
    const DWORD error = GetLastError();
    printf("%s: set %d, %s, context %s", name, set, now && now == format ? "kept" : "lost", c ? "yes" : "no");
    if (!c) printf(" (error %lu)", error);
    const BOOL used = c && use(dc, c);
    printf(", in use %d, our driver %s\n", used, find("wglCreateContextAttribsARB") ? "yes" : "no");
    use(0, 0);
    if (c) drop(c);
    FreeLibrary(gl);
    if (keep) FreeLibrary(gl);
    ReleaseDC(w, dc);
    DestroyWindow(w);
}

int main() {
    WNDCLASSW c = {CS_OWNDC, DefWindowProcW};
    c.lpszClassName = L"late";
    RegisterClassW(&c);
    window("never loaded", false, false);
    window("freed after it", true, false);
    window("loaded all the time", true, true);
}
