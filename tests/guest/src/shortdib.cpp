// Bitmaps with less memory than their headers say. Reading one ends where the memory does, and the program goes on; what is asked
// back never goes further than the program has room for.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <initializer_list>

int main() {
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    constexpr int kWidth = 432, kHeight = 64, kStride = kWidth * 3;
    HBITMAP bitmap = CreateCompatibleBitmap(screen, kWidth, kHeight);
    HGDIOBJ old = SelectObject(dc, bitmap);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), kWidth, kHeight, 1, 24, BI_RGB, 0, 0, 0, 0, 0};
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    const SIZE_T size = SIZE_T(kStride) * kHeight, half = (size / 2 / system.dwPageSize + 1) * system.dwPageSize;
    auto* bits = static_cast<BYTE*>(VirtualAlloc(nullptr, size * 2, MEM_RESERVE, PAGE_NOACCESS));
    VirtualAlloc(bits, half, MEM_COMMIT, PAGE_READWRITE);
    memset(bits, 0x55, half);
    for (WORD bpp : {8, 16, 24, 32}) {
        info.bmiHeader.biBitCount = bpp;
        struct { BITMAPINFOHEADER h; RGBQUAD colors[256]; } full{info.bmiHeader, {}};
        auto* i = reinterpret_cast<BITMAPINFO*>(&full);
        i->bmiHeader.biHeight = bpp == 8 ? kHeight * 3 : kHeight;
        StretchDIBits(dc, 0, 0, kWidth, kHeight, 0, 0, kWidth, kHeight, bits, i, DIB_RGB_COLORS, SRCCOPY);
        SetDIBits(dc, bitmap, 0, i->bmiHeader.biHeight, bits, i, DIB_RGB_COLORS);
        printf("%d bits: still here\n", bpp);
    }
    VirtualAlloc(bits, size, MEM_COMMIT, PAGE_READWRITE);
    info.bmiHeader.biBitCount = 24;
    printf("whole: %d\n", StretchDIBits(dc, 0, 0, kWidth, kHeight, 0, 0, kWidth, kHeight, bits, &info, DIB_RGB_COLORS, SRCCOPY));
    SelectObject(dc, old);
    // Room for 10 lines, and all of them asked for.
    memset(bits, 0xAA, size);
    info.bmiHeader.biHeight = 10;
    const int n = GetDIBits(dc, bitmap, 0, kHeight, bits, &info, DIB_RGB_COLORS);
    SIZE_T changed = 0;
    for (SIZE_T k = SIZE_T(kStride) * 10; k < size; ++k) changed += bits[k] != 0xAA;
    printf("room for 10: %d, %u bytes behind them changed\n", n, unsigned(changed));
}
