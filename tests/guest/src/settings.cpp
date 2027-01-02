// What SystemParametersInfo says of each setting that can be asked for: whether it is known, how many bytes are written, and the value, which for
// what a person may have changed is compared with the registry. Nothing is set.
#include <windows.h>
#include <cstdio>
#include <cstring>

struct Setting {
    UINT action;
    const char* name;
    const wchar_t* key = nullptr;    // below the person's Control Panel, where the setting is kept
    const wchar_t* value = nullptr;
    int without = 0;                 // what it is if it is not there
    bool yes_or_no = false;
};

static unsigned char g_out[1024];

// How many bytes the system writes, found by asking twice, over different contents.
static int ask(UINT action, UINT ui, UINT size, BOOL& ok, DWORD& error) {
    int written = 0;
    const int fills[] = {0x33, 0xCC};
    for (int fill : fills) {
        memset(g_out, fill, sizeof g_out);
        if (size) memcpy(g_out, &size, sizeof size);
        SetLastError(0);
        ok = SystemParametersInfoW(action, ui, g_out, 0);
        error = GetLastError();
        for (int i = written; i < int(sizeof g_out); ++i)
            if (g_out[i] != fill) written = i + 1;
    }
    return written;
}

static int registry(const Setting& s) {
    wchar_t path[200];
    swprintf(path, 200, L"Control Panel\\%ls", s.key);
    wchar_t text[64] = {};
    DWORD size = sizeof text - sizeof(wchar_t), type = 0;
    int v = s.without;
    if (RegGetValueW(HKEY_CURRENT_USER, path, s.value, RRF_RT_REG_SZ | RRF_RT_REG_DWORD, &type, text, &size) == 0) {
        if (type == REG_DWORD) memcpy(&v, text, 4);
        else v = !_wcsicmp(text, L"yes") ? 1 : _wtoi(text);
    }
    return s.yes_or_no ? v != 0 : v;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const wchar_t *kDesktop = L"Desktop", *kMouse = L"Mouse", *kKeyboard = L"Keyboard";
    const Setting numbers[] = {
        {SPI_GETBEEP, "beep", L"Sound", L"Beep", 1, true},
        {SPI_GETBORDER, "border"},
        {SPI_GETKEYBOARDSPEED, "keyboard speed", kKeyboard, L"KeyboardSpeed", 31},
        {SPI_GETKEYBOARDDELAY, "keyboard delay", kKeyboard, L"KeyboardDelay", 1},
        {SPI_GETICONTITLEWRAP, "icon titles wrap", L"Desktop\\WindowMetrics", L"IconTitleWrap", 1, true},
        {SPI_GETFASTTASKSWITCH, "fast task switch"},
        {SPI_GETDRAGFULLWINDOWS, "windows are dragged whole", kDesktop, L"DragFullWindows", 1, true},
        {SPI_GETSHOWSOUNDS, "show sounds", L"Accessibility\\ShowSounds", L"On", 0, true},
        {SPI_GETKEYBOARDPREF, "keyboard instead of mouse", L"Accessibility\\Keyboard Preference", L"On", 0, true},
        {SPI_GETSCREENREADER, "screen reader", L"Accessibility\\Blind Access", L"On", 0, true},
        {SPI_GETFONTSMOOTHING, "font smoothing", kDesktop, L"FontSmoothing", 1, true},
        {SPI_GETMOUSETRAILS, "mouse trails", kMouse, L"MouseTrails", 0},
        {SPI_GETSNAPTODEFBUTTON, "snap to the default button", kMouse, L"SnapToDefaultButton", 0, true},
        {SPI_GETMOUSEHOVERWIDTH, "hover width", kMouse, L"MouseHoverWidth", 4},
        {SPI_GETMOUSEHOVERHEIGHT, "hover height", kMouse, L"MouseHoverHeight", 4},
        {SPI_GETMOUSEHOVERTIME, "hover time", kMouse, L"MouseHoverTime", 400},
        {SPI_GETWHEELSCROLLLINES, "wheel lines", kDesktop, L"WheelScrollLines", 3},
        {SPI_GETWHEELSCROLLCHARS, "wheel characters", kDesktop, L"WheelScrollChars", 3},
        {SPI_GETMENUSHOWDELAY, "menu delay", kDesktop, L"MenuShowDelay", 400},
        {SPI_GETSHOWIMEUI, "input method window"},
        {SPI_GETMOUSESPEED, "mouse speed", kMouse, L"MouseSensitivity", 10},
        {SPI_GETSCREENSAVERRUNNING, "screen saver running"},
        {SPI_GETWINARRANGING, "windows are arranged", kDesktop, L"WindowArrangementActive", 1, true},
        {SPI_GETDRAGFROMMAXIMIZE, "dragged from maximized", kDesktop, L"DragFromMaximize", 1, true},
        {SPI_GETSNAPSIZING, "snap sizing", kDesktop, L"SnapSizing", 1, true},
        {SPI_GETDOCKMOVING, "dock moving", kDesktop, L"DockMoving", 1, true},
        {SPI_GETFOREGROUNDFLASHCOUNT, "flash count", kDesktop, L"ForegroundFlashCount", 7},
        {SPI_GETCARETWIDTH, "caret width", kDesktop, L"CaretWidth", 1},
        {SPI_GETMOUSECLICKLOCKTIME, "click lock time", kDesktop, L"ClickLockTime", 1200},
        {SPI_GETFONTSMOOTHINGTYPE, "font smoothing type", kDesktop, L"FontSmoothingType", 2},
        {SPI_GETFOCUSBORDERWIDTH, "focus border width", kDesktop, L"FocusBorderWidth", 1},
        {SPI_GETFOCUSBORDERHEIGHT, "focus border height", kDesktop, L"FocusBorderHeight", 1},
        {SPI_GETFONTSMOOTHINGORIENTATION, "font smoothing orientation", kDesktop, L"FontSmoothingOrientation", 1},
        {SPI_GETMESSAGEDURATION, "message duration", L"Accessibility", L"MessageDuration", 5},
        {SPI_GETMOUSEWHEELROUTING, "wheel routing", kDesktop, L"MouseWheelRouting", 2},
        {0x2022, "caret timeout", kDesktop, L"CaretTimeout", 5000},
    };
    for (const Setting& s : numbers) {
        BOOL ok;
        DWORD error;
        const int n = ask(s.action, 0, 0, ok, error);
        int v;
        memcpy(&v, g_out, sizeof v);
        printf("%s: %d, %d bytes, ", s.name, ok, n);
        if (!s.key) printf("%d\n", v);
        else if (v == registry(s)) printf("as the registry says\n");
        else printf("%d, the registry says %d\n", v, registry(s));
    }

    // The switches of the user interface: each is a bit of one value in the registry. Without it they are as for a new person, where all below are on
    // but the shadow of the mouse pointer.
    BYTE mask[8] = {0x9e, 0x1e, 0x07, 0x80, 0x12};
    DWORD size = sizeof mask;
    RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"UserPreferencesMask", RRF_RT_REG_BINARY, nullptr, mask, &size);
    const struct { UINT action; const char* name; } switches[] = {
        {SPI_GETACTIVEWINDOWTRACKING, "active window tracking"}, {SPI_GETMENUANIMATION, "menu animation"}, {SPI_GETCOMBOBOXANIMATION, "combo box animation"},
        {SPI_GETLISTBOXSMOOTHSCROLLING, "smooth scrolling of lists"}, {SPI_GETGRADIENTCAPTIONS, "gradient captions"}, {SPI_GETKEYBOARDCUES, "keyboard cues"},
        {SPI_GETACTIVEWNDTRKZORDER, "tracking to the top"}, {SPI_GETHOTTRACKING, "hot tracking"}, {SPI_GETMENUFADE, "menus fade"},
        {SPI_GETSELECTIONFADE, "selections fade"}, {SPI_GETTOOLTIPANIMATION, "tooltip animation"}, {SPI_GETTOOLTIPFADE, "tooltips fade"},
        {SPI_GETCURSORSHADOW, "pointer shadow"}, {SPI_GETMOUSESONAR, "sonar"}, {SPI_GETMOUSECLICKLOCK, "click lock"}, {SPI_GETMOUSEVANISH, "pointer vanishes"},
        {SPI_GETFLATMENU, "flat menus"}, {SPI_GETDROPSHADOW, "drop shadows"}, {SPI_GETUIEFFECTS, "effects"}, {SPI_GETDISABLEOVERLAPPEDCONTENT, "no overlapped content"},
        {SPI_GETCLIENTAREAANIMATION, "animation in windows"}, {0x1048, "ClearType"}, {0x104a, "speech recognition"}, {0x104c, "caret browsing"},
    };
    for (const auto& s : switches) {
        BOOL ok;
        DWORD error;
        const int n = ask(s.action, 0, 0, ok, error);
        int v;
        memcpy(&v, g_out, sizeof v);
        const UINT bit = (s.action - 0x1000) / 2;
        printf("%s: %d, %d bytes, %s\n", s.name, ok, n, v == (mask[bit / 8] >> (bit % 8) & 1) ? "as the registry says" : "not as the registry says");
    }

    const struct { UINT action, size; const char* name; } structures[] = {
        {SPI_GETMINIMIZEDMETRICS, sizeof(MINIMIZEDMETRICS), "minimized metrics"}, {SPI_GETFILTERKEYS, sizeof(FILTERKEYS), "filter keys"},
        {SPI_GETTOGGLEKEYS, sizeof(TOGGLEKEYS), "toggle keys"}, {SPI_GETMOUSEKEYS, sizeof(MOUSEKEYS), "mouse keys"},
        {SPI_GETSTICKYKEYS, sizeof(STICKYKEYS), "sticky keys"}, {SPI_GETACCESSTIMEOUT, sizeof(ACCESSTIMEOUT), "access timeout"},
        {SPI_GETSOUNDSENTRY, sizeof(SOUNDSENTRYW), "sound sentry"}, {SPI_GETANIMATION, sizeof(ANIMATIONINFO), "animation"},
        {SPI_GETAUDIODESCRIPTION, 12, "audio description"}, {SPI_GETTOUCHPREDICTIONPARAMETERS, 16, "touch prediction"},
    };
    for (const auto& s : structures) {
        BOOL ok;
        DWORD error;
        const int n = ask(s.action, s.size, s.size, ok, error);
        printf("%s: %d, %s;", s.name, ok, n == int(s.size) ? "all written" : "not all written");
        // The size in the structure and the one beside it; the first two are too small and right
        const UINT inside[] = {s.size - 4, s.size, s.size, s.size}, beside[] = {s.size, 0, 1, s.size + 4};
        for (int i = 0; i < 4; ++i) {
            ask(s.action, beside[i], inside[i], ok, error);
            printf(" %d", ok);
        }
        printf("\n");
    }

    int mouse[3] = {};
    printf("mouse: %d, %d %d %d\n", SystemParametersInfoW(SPI_GETMOUSE, 0, mouse, 0), mouse[0], mouse[1], mouse[2]);
    RECT menu = {};
    printf("menu: %d, %d\n", SystemParametersInfoW(SPI_GETMENURECT, 0, &menu, 0) || GetLastError() == ERROR_CALL_NOT_IMPLEMENTED,
           sizeof(void*) == 4 || (menu.right == GetSystemMetrics(SM_CXSCREEN) && menu.bottom == GetSystemMetrics(SM_CYSCREEN)));
    BOOL ok;
    DWORD error;
    ask(SPI_GETGRIDGRANULARITY, 0, 0, ok, error);
    printf("grid: %d, error %lu\n", ok, error);
    ask(SPI_GETWINDOWSEXTENSION, 0, 0, ok, error);
    printf("windows extension: %d, error %lu\n", ok, error);
    ask(SPI_GETSERIALKEYS, sizeof(SERIALKEYSW), sizeof(SERIALKEYSW), ok, error);
    printf("serial keys: %d, error %lu\n", ok, error);
    ask(0x7ffe, 0, 0, ok, error);
    printf("no such setting: %d, an error %d\n", ok, error != 0);

    // The mouse rests for as long as the setting says, if the program does not say how long
    HWND w = CreateWindowExW(0, L"Static", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    TRACKMOUSEEVENT t{sizeof t, TME_HOVER, w, HOVER_DEFAULT};
    TrackMouseEvent(&t);
    TRACKMOUSEEVENT now{sizeof now, TME_QUERY};
    TrackMouseEvent(&now);
    UINT hover = 0;
    SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &hover, 0);
    printf("hovers after the time that is set: %d\n", !now.hwndTrack || now.dwHoverTime == hover);
    DestroyWindow(w);
    printf("done\n");
}
