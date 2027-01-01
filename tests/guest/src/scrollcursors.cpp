// The cursors for scrolling with the middle button (32652 to 32662), which user32 has itself: where each points, its size, and whether it
// and its copy have a picture.
#include <initializer_list>

#include <stdio.h>
#include <windows.h>

namespace {

// How many pixels change when it is drawn, on white and on black.
int drawn(HICON icon) {
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER), 64, -64, 1, 32}};
    DWORD* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    bool changed[64 * 64]{};
    for (DWORD ground : {0xFFFFFFu, 0u}) {
        for (int i = 0; i < 64 * 64; ++i) bits[i] = ground;
        DrawIconEx(dc, 0, 0, icon, 0, 0, 0, nullptr, DI_NORMAL);
        GdiFlush();
        for (int i = 0; i < 64 * 64; ++i) changed[i] |= (bits[i] & 0xFFFFFF) != ground;
    }
    int count = 0;
    for (bool one : changed) count += one;
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return count;
}

}  // namespace

int main() {
    for (int id = 32652; id <= 32662; ++id) {
        HCURSOR cursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(id));
        ICONINFO info{};
        if (!cursor || !GetIconInfo(cursor, &info)) {
            printf("%d: none\n", id);
            continue;
        }
        BITMAP mask{};
        GetObjectW(info.hbmMask, sizeof mask, &mask);
        HICON copy = CopyIcon(cursor);
        const int all = drawn(cursor);
        printf("%d: points to %lu,%lu, %ldx%ld, %s, its copy is %s\n", id, info.xHotspot, info.yHotspot, mask.bmWidth, mask.bmHeight,
               all ? "a picture" : "empty", copy && drawn(copy) == all ? "the same" : "different");
        DestroyIcon(copy);
        DeleteObject(info.hbmMask);
        if (info.hbmColor) DeleteObject(info.hbmColor);
    }
}
