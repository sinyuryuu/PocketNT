// Windows' own cursors: each has the picture of the file that Control Panel\Cursors names for it, or the one user32 has for it, and is there
// once, in one size. Other numbers do not exist.
#include <initializer_list>

#include <stdio.h>
#include <windows.h>

namespace {

struct Look {
    int pixels = 0;  // that change when it is drawn, on white or on black
    DWORD sum = 2166136261u, x = 0, y = 0;
    LONG w = 0, h = 0;
};

Look look(HCURSOR cursor) {
    static DWORD* bits = nullptr;
    static HDC dc = nullptr;
    constexpr int kSide = 128;
    if (!dc) {
        BITMAPINFO info{{sizeof(BITMAPINFOHEADER), kSide, -kSide, 1, 32}};
        dc = CreateCompatibleDC(nullptr);
        SelectObject(dc, CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0));
    }
    Look l;
    static bool changed[kSide * kSide];
    for (bool& one : changed) one = false;
    for (DWORD ground : {0xFFFFFFu, 0u}) {
        for (int i = 0; i < kSide * kSide; ++i) bits[i] = ground;
        DrawIconEx(dc, 0, 0, cursor, 0, 0, 0, nullptr, DI_NORMAL);
        GdiFlush();
        for (int i = 0; i < kSide * kSide; ++i) {
            l.sum = (l.sum ^ (bits[i] & 0xFFFFFF)) * 16777619u;
            changed[i] |= (bits[i] & 0xFFFFFF) != ground;
        }
    }
    for (bool one : changed) l.pixels += one;
    ICONINFO info{};
    if (!GetIconInfo(cursor, &info)) return l;
    l.x = info.xHotspot, l.y = info.yHotspot;
    BITMAP mask{};
    GetObjectW(info.hbmMask, sizeof mask, &mask);
    l.w = mask.bmWidth, l.h = info.hbmColor ? mask.bmHeight : mask.bmHeight / 2;
    DeleteObject(info.hbmMask);
    if (info.hbmColor) DeleteObject(info.hbmColor);
    return l;
}

bool same(const Look& a, const Look& b) { return a.sum == b.sum && a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

struct Known { int id, group; const wchar_t* setting; };
constexpr Known kKnown[] = {
    {32512, 100, L"Arrow"}, {32513, 101, L"IBeam"}, {32514, 102, L"Wait"}, {32515, 103, L"Crosshair"}, {32516, 104, L"UpArrow"}, {32631, 113, L"NWPen"},
    {32642, 105, L"SizeNWSE"}, {32643, 106, L"SizeNESW"}, {32644, 107, L"SizeWE"}, {32645, 108, L"SizeNS"}, {32646, 109, L"SizeAll"}, {32648, 110, L"No"},
    {32649, 114, L"Hand"}, {32650, 111, L"AppStarting"}, {32651, 112, L"Help"}, {32663, 116, nullptr}, {32671, 117, L"Pin"}, {32672, 118, L"Person"},
};

HCURSOR set_one(const Known& k) {
    wchar_t text[400]{}, path[400]{};
    DWORD size = sizeof text - 2;
    if (k.setting) RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", k.setting, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, text, &size);
    ExpandEnvironmentStringsW(text, path, 400);
    if (*path) return static_cast<HCURSOR>(LoadImageW(nullptr, path, IMAGE_CURSOR, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE));
    return static_cast<HCURSOR>(LoadImageW(GetModuleHandleW(L"user32"), MAKEINTRESOURCEW(k.group), IMAGE_CURSOR, 0, 0, LR_DEFAULTSIZE));
}

}  // namespace

int main() {
    for (const Known& k : kKnown) {
        HCURSOR cursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(k.id)), set = set_one(k);
        if (!cursor || !set) {
            printf("%d: %s\n", k.id, cursor ? "its file cannot be read" : "none");
            continue;
        }
        const Look l = look(cursor);
        HCURSOR large = static_cast<HCURSOR>(LoadImageW(nullptr, MAKEINTRESOURCEW(k.id), IMAGE_CURSOR, 64, 64, LR_SHARED));
        HICON copy = CopyIcon(cursor);
        printf("%d: %s, %s, %s, a copy is %s, in another size it is %s\n", k.id, l.pixels ? "a picture" : "empty", same(l, look(set)) ? "the one that is set" : "not the one that is set",
               l.w == GetSystemMetrics(SM_CXCURSOR) ? "as wide as cursors are" : "of another width", copy && same(l, look(copy)) ? "the same" : "different", large == cursor ? "the same one" : "another");
        DestroyIcon(copy);
    }
    int own = 0, none = 0;
    for (int id = 32500; id <= 32680; ++id) {
        bool listed = false;
        for (const Known& k : kKnown) listed |= k.id == id;
        if (listed) continue;
        SetLastError(0);
        HCURSOR cursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(id));
        const DWORD error = GetLastError();
        if (!cursor) {
            ++none;
            if (error != ERROR_RESOURCE_NAME_NOT_FOUND && id != 32640 && id != 32641) printf("%d: error %lu\n", id, error);
        } else if (!look(cursor).pixels) {
            printf("%d: empty\n", id);
        } else {
            ++own;
        }
    }
    printf("%d more, and %d numbers that are none\n", own, none);
}
