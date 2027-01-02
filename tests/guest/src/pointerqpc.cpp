// Run in the isolated guest, not on the developer's Windows desktop.
// Each SendInput call creates a genuine queue event: no posted pointer MSG.
#include <windows.h>
#include <cstdio>
#include <cstdint>

static UINT downs,ups;
static UINT64 before_event,last_count;
static bool domain=true,stable=true,ordered=true,history=true,target_ok=true;
static LRESULT CALLBACK proc(HWND w,UINT m,WPARAM wp,LPARAM lp) {
    if(m==WM_POINTERDOWN||m==WM_POINTERUP) {
        if(m==WM_POINTERDOWN)++downs;else ++ups;
        const UINT id=GET_POINTERID_WPARAM(wp);
        POINTER_INFO p{},again{},past[2]{};
        const bool ok=GetPointerInfo(id,&p)!=FALSE;
        LARGE_INTEGER end{};
        QueryPerformanceCounter(&end);
        domain=domain&&ok&&p.PerformanceCount!=0&&
            p.PerformanceCount>=before_event&&p.PerformanceCount<=UINT64(end.QuadPart);
        ordered=ordered&&ok&&p.PerformanceCount>last_count;
        if(ok)last_count=p.PerformanceCount;
        target_ok=target_ok&&ok&&p.hwndTarget==w&&p.pointerType==PT_MOUSE&&
                  p.pointerFlags&(m==WM_POINTERDOWN?POINTER_FLAG_DOWN:POINTER_FLAG_UP);
        // Time has passed but another query in this handler is still of the
        // same actual pointer sample, not a new clock reading.
        Sleep(3);
        stable=stable&&GetPointerInfo(id,&again)&&p.PerformanceCount==again.PerformanceCount&&
            p.frameId==again.frameId&&p.dwTime==again.dwTime;
        UINT32 n=2;
        history=history&&GetPointerInfoHistory(id,&n,past)&&n==1&&past[0].PerformanceCount==p.PerformanceCount;
        return 0;
    }
    return DefWindowProcW(w,m,wp,lp);
}
static void pump(){
    MSG m;
    while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}
}
static bool event(bool down,UINT expected){
    LARGE_INTEGER start{};
    QueryPerformanceCounter(&start);
    before_event=UINT64(start.QuadPart);
    INPUT in{};in.type=INPUT_MOUSE;in.mi.dwFlags=down?MOUSEEVENTF_LEFTDOWN:MOUSEEVENTF_LEFTUP;
    if(SendInput(1,&in,sizeof in)!=1)return false;
    DWORD since=GetTickCount();
    do{pump();Sleep(1);}while((down?downs:ups)<expected&&GetTickCount()-since<1000);
    return (down?downs:ups)==expected;
}
int main(){
    WNDCLASSW c{};
    c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"PointerQpcFixture";
    if(!RegisterClassW(&c))return 1;
    HWND w=CreateWindowW(c.lpszClassName,L"Pointer QPC",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
        30,30,280,170,nullptr,nullptr,c.hInstance,nullptr);
    if(!w)return 2;
    using Enable=BOOL(WINAPI*)();
    auto enable=reinterpret_cast<Enable>(GetProcAddress(GetModuleHandleW(L"win32u.dll"),"NtUserEnableMouseInPointerForThread"));
    if(!enable||!enable())return 3;
    SetForegroundWindow(w);
    POINT at{40,40};ClientToScreen(w,&at);
    if(!SetCursorPos(at.x,at.y)||WindowFromPoint(at)!=w)return 4;
    pump();
    bool sequence=true;
    for(UINT i=1;i<=3;++i){
        sequence=event(true,i)&&sequence;
        Sleep(70);
        sequence=event(false,i)&&sequence;
        Sleep(80);
    }
    printf("three genuine press/release pairs: %d\n",sequence&&downs==3&&ups==3&&target_ok);
    printf("sample QPC is in receipt-clock bounds: %d\n",domain);
    printf("distinct events have ordered QPC values: %d\n",ordered);
    printf("repeat query preserves frame QPC: %d\n",stable);
    printf("single-frame history has identical QPC: %d\n",history);
    DestroyWindow(w);
    return sequence&&downs==3&&ups==3&&target_ok&&domain&&ordered&&stable&&history?0:5;
}
