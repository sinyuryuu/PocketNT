// A program gives the picture that the taskbar shows of its window: music players do, to show the cover.
#include <windows.h>
#include <dwmapi.h>

#include <cstdio>

static HBITMAP picture(int width, int height, int bits, bool clear) {
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof bi.bmiHeader, width, -height, 1, WORD(bits), BI_RGB};
    void* p = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
    if (b) memset(p, clear ? 0 : 0xFF, size_t(width) * height * bits / 8);
    return b;
}

static void show(const char* what, HRESULT r) { std::printf("%s: %08lx\n", what, static_cast<unsigned long>(r)); }

// Which of the two attributes it takes
static void asked(const char* what, int first, int second) {
    HWND w = CreateWindowExW(0, L"STATIC", L"iconicbitmap", WS_OVERLAPPEDWINDOW, 50, 50, 300, 200, nullptr, nullptr, nullptr, nullptr);
    HBITMAP b = picture(64, 48, 32, false);
    BOOL on = TRUE;
    const int both[] = {first, second};
    for (int a : both)
        if (a) std::printf("%s: %08lx, ", what, static_cast<unsigned long>(DwmSetWindowAttribute(w, a, &on, sizeof on)));
    std::printf("%s: thumbnail %08lx, ", what, static_cast<unsigned long>(DwmSetIconicThumbnail(w, b, 0)));
    std::printf("preview %08lx, ", static_cast<unsigned long>(DwmSetIconicLivePreviewBitmap(w, b, nullptr, 0)));
    std::printf("over %08lx\n", static_cast<unsigned long>(DwmInvalidateIconicBitmaps(w)));
    on = FALSE;
    if (first) DwmSetWindowAttribute(w, first, &on, sizeof on), std::printf("  not any more: thumbnail %08lx\n", static_cast<unsigned long>(DwmSetIconicThumbnail(w, b, 0)));
    DestroyWindow(w);
}

int main() {
    asked("neither", 0, 0);
    asked("always the program's", DWMWA_FORCE_ICONIC_REPRESENTATION, 0);
    asked("has one", DWMWA_HAS_ICONIC_BITMAP, 0);
    asked("both", DWMWA_HAS_ICONIC_BITMAP, DWMWA_FORCE_ICONIC_REPRESENTATION);
    HWND w = CreateWindowExW(0, L"STATIC", L"iconicbitmap", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 300, 200, nullptr, nullptr, nullptr, nullptr);
    HBITMAP small = picture(64, 48, 32, false), clear = picture(64, 48, 32, true), large = picture(4000, 3000, 32, false), plain = picture(64, 48, 24, false);
    show("thumbnail before it is asked for", DwmSetIconicThumbnail(w, small, 0));
    BOOL on = TRUE;
    show("always the program's", DwmSetWindowAttribute(w, DWMWA_FORCE_ICONIC_REPRESENTATION, &on, sizeof on));
    show("has one", DwmSetWindowAttribute(w, DWMWA_HAS_ICONIC_BITMAP, &on, sizeof on));
    show("thumbnail", DwmSetIconicThumbnail(w, small, 0));
    show("thumbnail with a frame", DwmSetIconicThumbnail(w, small, DWM_SIT_DISPLAYFRAME));
    show("nothing in it", DwmSetIconicThumbnail(w, clear, 0));
    show("too large", DwmSetIconicThumbnail(w, large, 0));
    show("24 bits", DwmSetIconicThumbnail(w, plain, 0));
    show("no bitmap", DwmSetIconicThumbnail(w, nullptr, 0));
    show("no window", DwmSetIconicThumbnail(nullptr, small, 0));
    POINT at{5, 5};
    show("preview", DwmSetIconicLivePreviewBitmap(w, small, nullptr, 0));
    show("preview at a place", DwmSetIconicLivePreviewBitmap(w, small, &at, DWM_SIT_DISPLAYFRAME));
    show("preview, no bitmap", DwmSetIconicLivePreviewBitmap(w, nullptr, nullptr, 0));
    show("old ones are over", DwmInvalidateIconicBitmaps(w));
    show("old ones of no window", DwmInvalidateIconicBitmaps(nullptr));
    for (int i = 0; i < 300; ++i)
        if (HRESULT r = DwmSetIconicThumbnail(w, small, 0); r < 0) return show("many", r), 1;
    DestroyWindow(w);
    show("a window that is gone", DwmSetIconicThumbnail(w, small, 0));
    show("old ones of one that is gone", DwmInvalidateIconicBitmaps(w));
}
