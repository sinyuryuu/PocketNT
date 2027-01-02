#include <windows.h>
#include <cstdio>
#include <cstdint>

using Enable = BOOL(WINAPI*)(HWND, BOOL);
int main() {
    auto enable = reinterpret_cast<Enable>(GetProcAddress(GetModuleHandleW(L"win32u.dll"),
                                                            "NtUserEnableMouseInPointerForWindow"));
    if (!enable) return 1;
    HWND a = CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,32,32,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    HWND b = CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,32,32,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!a || !b) return 2;
    auto call = [&](HWND w, BOOL value, bool ok, DWORD error=0) {
        SetLastError(0);
        BOOL r = enable(w,value);
        return (r != 0) == ok && (ok || GetLastError()==error);
    };
    bool disabled = call(a,FALSE,true) && call(a,TRUE,false,ERROR_ACCESS_DENIED) && call(a,FALSE,true);
    bool enabled = call(b,TRUE,true) && call(b,TRUE,true) && call(b,FALSE,false,ERROR_ACCESS_DENIED) && call(b,TRUE,true);
    bool invalid = call(b,2,false,ERROR_INVALID_PARAMETER) && call(nullptr,TRUE,false,ERROR_INVALID_WINDOW_HANDLE);
    DestroyWindow(a);
    bool stale = call(a,TRUE,false,ERROR_INVALID_WINDOW_HANDLE);
    auto query = [&](UINT id) {
        POINTER_INFO info{};
        info.pointerId=0x12345678;
        UINT n=2;
        POINTER_INFO history[2]{};
        history[0].pointerId=0xabcdef01;
        SetLastError(0);
        bool one=!GetPointerInfo(id,&info)&&GetLastError()==ERROR_INVALID_PARAMETER&&info.pointerId==0x12345678;
        SetLastError(0);
        bool many=!GetPointerInfoHistory(id,&n,history)&&GetLastError()==ERROR_INVALID_PARAMETER&&
            n==2&&history[0].pointerId==0xabcdef01;
        return one&&many;
    };
    bool no_frame=query(0)&&query(0xffffffff);
    MSG m{};
    // Ordinary posted pointer message has no real hardware sample even if an implementation accepts it.
    if (PostMessageW(b,WM_POINTERDOWN,1,0)) PeekMessageW(&m,b,WM_POINTERDOWN,WM_POINTERDOWN,PM_REMOVE);
    bool posted=query(1);
    printf("window disabled is immutable: %d\n",disabled);
    printf("window enabled is immutable: %d\n",enabled);
    printf("invalid window or flag: %d\n",invalid);
    printf("destroyed window rejected: %d\n",stale);
    printf("no pointer sample: %d\n",no_frame);
    printf("posted message cannot create a sample: %d\n",posted);
    DestroyWindow(b);
    return disabled&&enabled&&invalid&&stale&&no_frame&&posted?0:3;
}
