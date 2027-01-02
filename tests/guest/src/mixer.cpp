// What a volume mixer sees of other programs that play, and does to them. "mixer play" is such a program: it plays silence until it is told to stop.
#include <windows.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <stdio.h>

static IMMDevice* speakers() {
    IMMDeviceEnumerator* all = nullptr;
    IMMDevice* d = nullptr;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&all));
    if (all) all->GetDefaultAudioEndpoint(eRender, eConsole, &d);
    return d;
}

static int play(const char* stop, const char* end) {
    IAudioClient* client = nullptr;
    WAVEFORMATEX* f = nullptr;
    IMMDevice* d = speakers();
    if (!d || FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client)))) return 1;
    client->GetMixFormat(&f);
    if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, f, nullptr)) || FAILED(client->Start())) return 1;
    WaitForSingleObject(OpenEventA(SYNCHRONIZE, FALSE, stop), 20000);
    client->Stop();
    WaitForSingleObject(OpenEventA(SYNCHRONIZE, FALSE, end), 20000);
    return 0;
}

struct Program {
    HANDLE stop, end, process;
    DWORD pid;
};
static Program start(const char* name) {
    char self[MAX_PATH], stop[40], end[40], command[400];
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    snprintf(stop, sizeof stop, "mixer stop %s", name), snprintf(end, sizeof end, "mixer end %s", name);
    Program p{CreateEventA(nullptr, TRUE, FALSE, stop), CreateEventA(nullptr, TRUE, FALSE, end), nullptr, 0};
    snprintf(command, sizeof command, "\"%s\" play \"%s\" \"%s\"", self, stop, end);
    STARTUPINFOA si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    CreateProcessA(nullptr, command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    p.process = pi.hProcess, p.pid = pi.dwProcessId;
    return p;
}

template <typename I>
struct Heard : I {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!IsEqualIID(id, IID_IUnknown) && !IsEqualIID(id, __uuidof(I))) return *out = nullptr, E_NOINTERFACE;
        *out = this;
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
};
static volatile LONG g_new;       // the program of the last new session
static volatile LONG g_state = -1, g_volume = -1, g_muted = -1;
struct New final : Heard<IAudioSessionNotification> {
    HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl* s) override {
        IAudioSessionControl2* more = nullptr;
        DWORD pid = 0;
        if (SUCCEEDED(s->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&more)))) more->GetProcessId(&pid), more->Release();
        g_new = static_cast<LONG>(pid);
        return S_OK;
    }
};
struct Changes final : Heard<IAudioSessionEvents> {
    HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float v, WINBOOL mute, LPCGUID) override { return g_volume = static_cast<LONG>(v * 100 + 0.5f), g_muted = mute, S_OK; }
    HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD, float*, DWORD, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState s) override { return g_state = s, S_OK; }
    HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason) override { return S_OK; }
};
static const char* soon(const volatile LONG& value, LONG wanted) {
    for (int i = 0; i < 50 && value != wanted; ++i) Sleep(100);
    return value == wanted ? "yes" : "no";
}

static IAudioSessionControl2* session(IAudioSessionManager2* manager, DWORD pid, int* count) {
    IAudioSessionEnumerator* all = nullptr;
    IAudioSessionControl2* found = nullptr;
    int n = 0;
    *count = 0;
    if (FAILED(manager->GetSessionEnumerator(&all))) return nullptr;
    all->GetCount(&n);
    for (int i = 0; i < n; ++i) {
        IAudioSessionControl* s = nullptr;
        IAudioSessionControl2* more = nullptr;
        DWORD of = 0;
        all->GetSession(i, &s);
        s->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&more));
        if (more->GetProcessId(&of) == S_OK && of == pid) ++*count, found = more;
    }
    return found;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (argc > 3) return play(argv[2], argv[3]);
    IAudioSessionManager2* manager = nullptr;
    IMMDevice* d = speakers();
    if (!d || FAILED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&manager)))) return printf("no speakers\n"), 1;
    New fresh;
    Changes changes;
    int count = 0;
    session(manager, 0, &count);  // notices come only to who has asked for the list
    printf("listening: %08lx\n", static_cast<unsigned long>(manager->RegisterSessionNotification(&fresh)));
    Program one = start("one");
    printf("the first program: told of it: %s\n", soon(g_new, static_cast<LONG>(one.pid)));
    Program two = start("two");
    printf("the second program: told of it: %s\n", soon(g_new, static_cast<LONG>(two.pid)));
    session(manager, two.pid, &count);
    printf("sessions of the second: %d\n", count);
    IAudioSessionControl2* s = session(manager, one.pid, &count);
    printf("sessions of the first: %d\n", count);
    if (s) {
        ISimpleAudioVolume* volume = nullptr;
        AudioSessionState state = AudioSessionStateExpired;
        LPWSTR id = nullptr;
        float v = -1;
        WINBOOL mute = -1;
        GUID a{}, b{};
        int others = 0;
        s->RegisterAudioSessionNotification(&changes);
        s->GetState(&state);
        s->GetSessionInstanceIdentifier(&id);
        s->GetGroupingParam(&a);
        if (auto* other = session(manager, two.pid, &others)) other->GetGroupingParam(&b);
        printf("state: %d, system's sounds: %s, its file is %s, a slider of its own: %s\n", state, s->IsSystemSoundsSession() == S_OK ? "yes" : "no",
               id && wcsstr(id, L"mixer.exe") ? "named" : "not named", IsEqualGUID(a, b) ? "no" : "yes");
        s->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&volume));
        volume->GetMasterVolume(&v), volume->GetMute(&mute);
        printf("volume %.2f, mute %d\n", v, mute);
        HRESULT hr = volume->SetMasterVolume(0.25f, nullptr);
        printf("set: %08lx, told of it: %s\n", static_cast<unsigned long>(hr), soon(g_volume, 25));
        volume->SetMute(TRUE, nullptr);
        printf("muted: told of it: %s\n", soon(g_muted, 1));
        // Who comes later sees the same.
        volume->GetMasterVolume(&v), volume->GetMute(&mute);
        printf("volume %.2f, mute %d\n", v, mute);
        volume->SetMute(FALSE, nullptr);
        volume->GetMasterVolume(&v), volume->GetMute(&mute);
        printf("volume %.2f, mute %d\n", v, mute);
        if (auto* other = session(manager, two.pid, &others); other && SUCCEEDED(other->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&volume))))
            volume->GetMasterVolume(&v), printf("the other's volume: %.2f\n", v);
        SetEvent(one.stop);
        printf("it stops: told of it: %s\n", soon(g_state, AudioSessionStateInactive));
        SetEvent(one.end);
        WaitForSingleObject(one.process, 5000);
        printf("it ends: told of it: %s\n", soon(g_state, AudioSessionStateExpired));
        session(manager, one.pid, &count);
        printf("its sessions: %d\n", count);
        s->UnregisterAudioSessionNotification(&changes);
    }
    SetEvent(two.stop), SetEvent(two.end);
    printf("no longer listening: %08lx, once more: %08lx\n", static_cast<unsigned long>(manager->UnregisterSessionNotification(&fresh)),
           static_cast<unsigned long>(manager->UnregisterSessionNotification(&fresh)));
    return 0;
}
