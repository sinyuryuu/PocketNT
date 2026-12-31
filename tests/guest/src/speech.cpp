// Windows speaks a text: its speech library finds a voice and our output, and takes about as long as somebody would.
#include <initguid.h>
#include <windows.h>
#include <sapi.h>
#include <stdio.h>

int main() {
    CoInitialize(nullptr);
    ISpVoice* v = nullptr;
    HRESULT r = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, reinterpret_cast<void**>(&v));
    if (FAILED(r)) return printf("no voice: %08lx\n", r), 1;
    ISpObjectToken* t = nullptr;
    WCHAR* id = nullptr;
    if (SUCCEEDED(v->GetVoice(&t)) && SUCCEEDED(t->GetId(&id))) printf("voice: %s\n", wcsstr(id, L"\\Voices\\Tokens\\") ? "ok" : "strange");
    v->SetVolume(1);  // hardly to be heard
    DWORD since = GetTickCount();
    r = v->Speak(L"One, two, three, four, five.", SPF_DEFAULT, nullptr);
    DWORD ms = GetTickCount() - since;
    if (r == S_OK && ms > 1000 && ms < 15000) puts("spoken: ok");
    else printf("spoken: %08lx after %lu ms\n", r, ms);
    ISpObjectToken* out = nullptr;
    WCHAR* name = nullptr;
    if (SUCCEEDED(v->GetOutputObjectToken(&out)) && out && SUCCEEDED(out->GetStringValue(nullptr, &name))) printf("on: %ls\n", name);
    v->Release();
}
