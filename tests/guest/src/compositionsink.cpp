#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <winternl.h>

// Windows 11 x64/ARM64: a DesktopWindowXamlSource and its input site each
// create a Composition sink with three type-2 records naming their own HWND.
using Create = LONG (WINAPI *)(const void*, HANDLE*);
using Query = LONG (WINAPI *)(HANDLE, LUID*);
static uint64_t value(LUID id) { return (uint64_t(uint32_t(id.HighPart)) << 32) | id.LowPart; }
static LONG make(Create create, HWND target, HANDLE* out) {
    uint64_t desc[0x128 / sizeof(uint64_t)]{};
    desc[0] = sizeof(desc);
    const unsigned records[] = {0x08, 0x78, 0xb0};
    for (unsigned offset : records) {
        desc[offset / 8] = 2;
        desc[offset / 8 + 1] = uintptr_t(target);
    }
    return create(desc, out);
}
int main(int argc,char** argv) {
    auto lib=LoadLibraryW(L"win32u.dll");
    auto create=(Create)GetProcAddress(lib,"NtCreateCompositionInputSink");
    auto query=(Query)GetProcAddress(lib,"NtQueryCompositionInputSinkLuid");
    HINSTANCE hi=GetModuleHandleW(nullptr);
    HWND a=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"",WS_POPUP,0,0,90,50,nullptr,nullptr,hi,nullptr);
    HWND b=CreateWindowExW(0,L"STATIC",L"",WS_CHILD,0,0,0,0,a,nullptr,hi,nullptr);
    HANDLE ha{},hb{},copy{},ev{};
    LUID la{},lb{},sample{};
    if(!a || !b || !create || !query) {std::puts("fixture unavailable");return 1;}
    LONG ra=make(create,a,&ha),rb=make(create,b,&hb);
    if(ra || rb || !ha || !hb) { std::printf("sink create failed: %lx %lx\n",ra,rb);return 2; }
    bool pair=!query(ha,&la) && !query(hb,&lb) && value(la) && value(lb) && value(la)!=value(lb);
    bool stable=!query(ha,&sample)&&value(sample)==value(la)&&
                DuplicateHandle(GetCurrentProcess(),ha,GetCurrentProcess(),&copy,0,FALSE,DUPLICATE_SAME_ACCESS)&&
                !query(copy,&sample)&&value(sample)==value(la);
    const LUID mark{0xabcdef01,0x12345678};
    const DWORD rights[]={0,1,2,3,READ_CONTROL};
    bool access=true;
    for (DWORD desired:rights) {
        HANDLE limited{};sample=mark;
        if(!DuplicateHandle(GetCurrentProcess(),ha,GetCurrentProcess(),&limited,desired,FALSE,0)){access=false;continue;}
        LONG result=query(limited,&sample);
        access=access&&((desired&1)?(result==0&&value(sample)==value(la)):
                                      (DWORD(result)==0xc0000022&&value(sample)==value(mark)));
        CloseHandle(limited);
    }
    using QueryObject=LONG (NTAPI*)(HANDLE,OBJECT_INFORMATION_CLASS,PVOID,ULONG,PULONG);
    auto qo=(QueryObject)GetProcAddress(GetModuleHandleW(L"ntdll"),"NtQueryObject");
    bool normalized=true;
    struct Mapping {DWORD desired, grant;};
    const Mapping mappings[]={{4,0},{GENERIC_READ,READ_CONTROL|1},{GENERIC_WRITE,READ_CONTROL|2},
                              {GENERIC_EXECUTE,READ_CONTROL},{MAXIMUM_ALLOWED,0}};
    for(auto m:mappings){
        HANDLE target{}; PUBLIC_OBJECT_BASIC_INFORMATION bi{};
        if(!qo || !DuplicateHandle(GetCurrentProcess(),ha,GetCurrentProcess(),&target,m.desired,FALSE,0)){
            normalized=false;continue;
        }
        normalized=normalized&&qo(target,ObjectBasicInformation,&bi,sizeof(bi),nullptr)==0&&bi.GrantedAccess==m.grant;
        CloseHandle(target);
    }
    HANDLE excessive{};
    normalized=normalized&&!DuplicateHandle(GetCurrentProcess(),ha,GetCurrentProcess(),&excessive,GENERIC_ALL,FALSE,0);
    if(excessive)CloseHandle(excessive);
    bool bounded=true;
    if (argc==2 && !std::strcmp(argv[1],"--require-bounded-duplicates")) {
        // Guest-only limitation: until a sink has an audited object DACL,
        // duplicating a zero-access handle must not reacquire read access.
        HANDLE limited{},regained{};
        bounded=DuplicateHandle(GetCurrentProcess(),ha,GetCurrentProcess(),&limited,0,FALSE,0)&&
                !DuplicateHandle(GetCurrentProcess(),limited,GetCurrentProcess(),&regained,1,FALSE,0);
        if(regained)CloseHandle(regained);
        if(limited)CloseHandle(limited);
        std::printf("regrant without modeled DACL denied: %d\n",bounded);
    }
    ev=CreateEventW(nullptr,FALSE,FALSE,nullptr); sample=mark;
    bool wrong=ev&&DWORD(query(ev,&sample))==0xc0000024&&value(sample)==value(mark);
    if(ev)CloseHandle(ev);
    CloseHandle(ha);CloseHandle(hb); DestroyWindow(a);
    bool live=copy&&!query(copy,&sample)&&value(sample)==value(la);
    if(copy)CloseHandle(copy);
    sample=mark;bool closed=copy&&DWORD(query(copy,&sample))==0xc0000008&&value(sample)==value(mark);
    std::printf("two independent window sinks: %d\nrepeat and duplicate: %d\nper-handle query access: %d\nwrong type preserves output: %d\nretained after window close: %d\nclosed handle preserves output: %d\n",pair,stable,access,wrong,live,closed);
    std::printf("normalized duplicate access: %d\n",normalized);
    return pair&&stable&&access&&wrong&&live&&closed&&normalized&&bounded ? 0:3;
}
