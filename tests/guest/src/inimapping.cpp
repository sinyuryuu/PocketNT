// win.ini and system.ini are names for places in the registry (IniFileMapping there): what programs read of them, where it goes what they
// write, and the list of sound codecs, which Windows makes of [drivers32]. Old games play ADPCM with it.
#include <windows.h>
#include <mmreg.h>
#include <msacm.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

static void value(const char *file, const char *section, const char *name) {
    char text[300];
    GetPrivateProfileStringA(section, name, "(nothing)", text, sizeof text, file);
    printf("%s [%s] %s = %s\n", file, section, name, text);
}

static bool has(const char *file, const char *section, const char *name) {  // in the list of the section's names
    static char all[65536];
    GetPrivateProfileStringA(section, nullptr, "", all, sizeof all, file);
    for (const char *p = all; *p; p += strlen(p) + 1)
        if (!lstrcmpiA(p, name)) return true;
    return false;
}

static void registry(const char *what, const char *key, const char *name) {
    char text[300] = "";
    DWORD size = sizeof text;
    const LSTATUS s = RegGetValueA(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, text, &size);
    printf("%s: %ld %s\n", what, s, text);
}

static int g_codecs;
static BOOL CALLBACK codec(HACMDRIVERID id, DWORD_PTR, DWORD) {
    ACMDRIVERDETAILSA d{};
    d.cbStruct = sizeof d;
    if (!acmDriverDetailsA(id, &d, 0))
        for (const char *known : {"Microsoft IMA ADPCM", "MS-ADPCM", "Microsoft CCITT G.711", "Microsoft GSM 6.10", "MS-PCM"}) g_codecs += !strcmp(d.szShortName, known);
    return TRUE;
}

int main() {
    value("system.ini", "drivers32", "msacm.msadpcm");
    value("SYSTEM.INI", "Drivers32", "vidc.msvc");
    value("system.ini", "boot", "shell");
    value("system.ini", "mci", "waveaudio");
    value("system.ini", "mci32", "waveaudio");
    value("win.ini", "intl", "iMeasure");
    value("win.ini", "windows", "DoubleClickSpeed");
    value("win.ini", "colors", "Window");
    value("win.ini", "fonts", "Arial (TrueType)");
    value("win.ini", "desktop", "TileWallpaper");
    value("win.ini", "clock", "nothing");
    value("win.ini", "pocketnt", "nothing");
    value("c:\\t\\system.ini", "drivers32", "msacm.msadpcm");  // another file of the same name
    printf("listed: %d %d %d\n", has("system.ini", "drivers32", "msacm.imaadpcm"), has("win.ini", "intl", "sDecimal"), has("win.ini", "windows", "DoubleClickSpeed"));

    const char *key = "Software\\Microsoft\\Windows NT\\CurrentVersion\\Windows";
    printf("write %d\n", WriteProfileStringA("windows", "PocketNTTest", "to the registry"));
    char text[100];
    GetProfileStringA("windows", "PocketNTTest", "(nothing)", text, sizeof text);
    printf("read %s\n", text);
    registry("in the registry", key, "PocketNTTest");
    printf("remove %d\n", WriteProfileStringA("windows", "PocketNTTest", nullptr));
    registry("after that", key, "PocketNTTest");
    printf("write %d\n", WriteProfileStringA("pocketnt", "test", "to the file"));
    value("win.ini", "pocketnt", "test");
    printf("remove %d\n", WriteProfileStringA("pocketnt", nullptr, nullptr));
    value("win.ini", "pocketnt", "test");

    acmDriverEnum(codec, 0, 0);
    printf("codecs: %d\n", g_codecs);
    union { ADPCMWAVEFORMAT f; char room[sizeof(ADPCMWAVEFORMAT) + 7 * sizeof(ADPCMCOEFSET)]; } from{};
    from.f.wfx = {WAVE_FORMAT_ADPCM, 1, 22050, 11155, 512, 4, 32};
    from.f.wSamplesPerBlock = 1012;
    from.f.wNumCoef = 7;
    const short sets[7][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
    for (int i = 0; i < 7; ++i) from.f.aCoef[i].iCoef1 = sets[i][0], from.f.aCoef[i].iCoef2 = sets[i][1];
    WAVEFORMATEX to{WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0};
    HACMSTREAM stream{};
    DWORD size = 0;
    const MMRESULT r = acmStreamOpen(&stream, nullptr, &from.f.wfx, &to, nullptr, 0, 0, 0);
    if (!r) acmStreamSize(stream, 512, &size, ACM_STREAMSIZEF_SOURCE);
    printf("ADPCM: %u, a block is %lu bytes of sound\n", r, size);
}
