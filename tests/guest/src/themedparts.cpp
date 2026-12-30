// A themed frame of which only a part is to be drawn (the clip of DrawThemeBackground): that part looks as it does in the whole
// frame, and nothing changes around it. A group box leaves its text out this way.
#include <windows.h>

#include <uxtheme.h>
#include <winternl.h>

#include <cstdio>

extern "C" NTSTATUS NTAPI NtOpenSection(HANDLE*, ACCESS_MASK, OBJECT_ATTRIBUTES*);

static constexpr int kW = 340, kH = 160;
static constexpr DWORD kGround = 0xF0F0F0;

struct Picture {
    HDC dc = CreateCompatibleDC(nullptr);
    DWORD* px = nullptr;
    Picture() {
        BITMAPINFO b{{sizeof(BITMAPINFOHEADER), kW, -kH, 1, 32}};
        SelectObject(dc, CreateDIBSection(dc, &b, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0));
        for (int i = 0; i < kW * kH; ++i) px[i] = kGround;
    }
};

static void part(HTHEME t, const char* what, int id, int state, const RECT& clip) {
    const RECT all{20, 20, 320, 140};
    Picture whole, some;
    DrawThemeBackground(t, whole.dc, id, state, &all, nullptr);
    DrawThemeBackground(t, some.dc, id, state, &all, &clip);
    GdiFlush();
    int in = 0, around = 0, drawn = 0;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const DWORD a = whole.px[y * kW + x] & 0xFFFFFF, b = some.px[y * kW + x] & 0xFFFFFF;
            if (PtInRect(&clip, POINT{x, y})) in += a != b, drawn += a != kGround;
            else around += b != kGround;
        }
    printf("%s: %s, wrong pixels %d in it, %d around it\n", what, drawn ? "drawn" : "empty", in, around);
}

int main() {
    // The style is loaded for the first program that has windows, or that looks for it.
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, L"\\Sessions\\1\\Windows\\ThemeSection");
    OBJECT_ATTRIBUTES oa{sizeof oa};
    oa.ObjectName = &name;
    HANDLE section = nullptr;
    NtOpenSection(&section, SECTION_MAP_READ, &oa);

    HTHEME button = OpenThemeData(nullptr, L"BUTTON"), tab = OpenThemeData(nullptr, L"TAB");
    part(button, "a group box, its left side", 4 /*BP_GROUPBOX*/, 1, RECT{20, 20, 27, 140});
    part(button, "a group box, right of the text", 4, 1, RECT{90, 20, 320, 140});
    part(button, "a group box, below the text", 4, 1, RECT{27, 32, 90, 140});
    part(button, "a group box, all of it", 4, 1, RECT{0, 0, kW, kH});
    part(button, "a button, its middle", 1 /*BP_PUSHBUTTON*/, 1, RECT{100, 60, 200, 100});
    part(tab, "the page of a tab, its lower half", 9 /*TABP_PANE*/, 0, RECT{20, 80, 320, 140});
}
