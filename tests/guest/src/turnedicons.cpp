// A picture without transparency of its own is drawn in two steps: where its mask is set, what is below it stays, and then the colours are
// turned into that (XOR). So a white point where the mask is set turns the ground around: the text pointer in the larger sizes is made so.
#include <windows.h>
#include <stdio.h>
#include <initializer_list>

static DWORD* bits;
static HDC dc;

static HBITMAP picture(const DWORD (&of)[16]) {
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER), 4, -4, 1, 32}};
    DWORD* to = nullptr;
    HBITMAP made = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&to), nullptr, 0);
    for (int i = 0; i < 16; ++i) to[i] = of[i];
    return made;
}

static void draw(const char* what, HICON icon, int size, UINT flags) {
    for (DWORD ground : {0xFFFFFFu, 0u, 0x808080u, 0x204060u}) {
        for (int i = 0; i < 64; ++i) bits[i] = ground;
        const BOOL drawn = DrawIconEx(dc, 0, 0, icon, size, size, 0, nullptr, flags);
        GdiFlush();
        printf("%s on %06lx: %d,", what, ground, drawn);
        // One point of each of the eight kinds: the upper row of the picture, then the lower one.
        const int step = size / 4;
        for (int i = 0; i < 8; ++i) printf(" %06lx", bits[(i / 4) * step * 2 * 8 + (i % 4) * step] & 0xFFFFFF);
        printf("\n");
    }
}

int main() {
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER), 8, -8, 1, 32}};
    dc = CreateCompatibleDC(nullptr);
    SelectObject(dc, CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0));
    // Two rows with the mask set, two without, with the same colours.
    const DWORD colours[16] = {0, 0xFFFFFF, 0xFF0000, 0x123456, 0, 0xFFFFFF, 0xFF0000, 0x123456, 0, 0xFFFFFF, 0xFF0000, 0x123456, 0, 0xFFFFFF, 0xFF0000, 0x123456};
    const BYTE mask[8] = {0xF0, 0, 0xF0, 0, 0, 0, 0, 0};
    for (BOOL icon : {TRUE, FALSE}) {
        ICONINFO of{icon, 0, 0, CreateBitmap(4, 4, 1, 1, mask), picture(colours)};
        HICON made = CreateIconIndirect(&of);
        printf("%s: %s\n", icon ? "an icon" : "a pointer", made ? "made" : "not made");
        draw("as it is", made, 4, DI_NORMAL);
        draw("twice as large", made, 8, DI_NORMAL);
        draw("its colours only", made, 4, DI_IMAGE);
        draw("its mask only", made, 4, DI_MASK);
        HICON copy = CopyIcon(made);
        draw("a copy", copy, 4, DI_NORMAL);
        DestroyIcon(copy);
        DestroyIcon(made);
    }
    // Windows' text pointer, as large as on a screen at 200 %: something of it is seen on every ground.
    HCURSOR beam = static_cast<HCURSOR>(LoadImageW(GetModuleHandleW(L"user32"), MAKEINTRESOURCEW(101), IMAGE_CURSOR, 64, 64, 0));
    info.bmiHeader.biWidth = 64, info.bmiHeader.biHeight = -64;
    SelectObject(dc, CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0));
    for (DWORD ground : {0xFFFFFFu, 0u, 0x808080u}) {
        for (int i = 0; i < 64 * 64; ++i) bits[i] = ground;
        DrawIconEx(dc, 0, 0, beam, 0, 0, 0, nullptr, DI_NORMAL);
        GdiFlush();
        bool seen = false;
        for (int i = 0; i < 64 * 64; ++i) seen |= (bits[i] & 0xFFFFFF) == (ground ^ 0xFFFFFF);
        printf("the text pointer on %06lx: %s\n", ground, seen ? "seen" : "not seen");
    }
}
