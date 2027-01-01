// Which fields EnumDisplaySettings fills for what is in use and for the modes of the list. WinUI 3 asks for the orientation.
#include <windows.h>

#include <cstdio>

static void show(const char* name, DWORD mode, DWORD flags) {
    DEVMODEW m;
    memset(&m, 0xCC, sizeof m);
    m.dmSize = sizeof m, m.dmDriverExtra = 0;
    const BOOL ok = EnumDisplaySettingsExW(nullptr, mode, &m, flags);
    printf("%s: %d, %ls, fields %08lx, orientation %lu, fixed output %lu\n", name, ok, m.dmDeviceName, m.dmFields, m.dmDisplayOrientation, m.dmDisplayFixedOutput);
}

int main() {
    show("in use", ENUM_CURRENT_SETTINGS, 0);
    show("in use, as the display has it", ENUM_CURRENT_SETTINGS, EDS_RAWMODE);
    show("in use, turned", ENUM_CURRENT_SETTINGS, EDS_ROTATEDMODE);
    show("in the registry", ENUM_REGISTRY_SETTINGS, 0);
    show("the first of the list", 0, 0);
    DEVMODEW m{};
    m.dmSize = sizeof m;
    EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &m);
    printf("the same again: %ld\n", ChangeDisplaySettingsW(&m, CDS_TEST));
    m.dmFields = DM_DISPLAYORIENTATION;
    printf("its orientation alone: %ld\n", ChangeDisplaySettingsW(&m, CDS_TEST));
}
