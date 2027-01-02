// Public WDK D3DKMT software-context relative priority contract.
// These 64-bit parameter layouts are exercised by the native x64 and ARM64 fixture.
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <climits>
#include <initializer_list>
using Fn = LONG (WINAPI *)(void*);
using U = uint32_t;
using I = int32_t;
constexpr LONG invalid = static_cast<LONG>(0xc000000d);
struct Adapter { U handle; LUID luid; U sources; BOOL precise; };
struct Enum { U count; Adapter* adapters; };
struct Info { U handle, type; void* target; U size; };
struct Priority { U context; I value; };
static_assert(sizeof(Adapter)==20 && sizeof(Enum)==16 && sizeof(Info)==24 && sizeof(Priority)==8);
int main() {
    HMODULE gdi = LoadLibraryW(L"gdi32.dll");
    auto getfn = [&](const char* n) { return reinterpret_cast<Fn>(GetProcAddress(gdi,n)); };
    auto enumerate=getfn("D3DKMTEnumAdapters2"), info=getfn("D3DKMTQueryAdapterInfo");
    auto create_device=getfn("D3DKMTCreateDevice"), destroy_device=getfn("D3DKMTDestroyDevice");
    auto create=getfn("D3DKMTCreateContextVirtual"), create_old=getfn("D3DKMTCreateContext");
    auto destroy=getfn("D3DKMTDestroyContext"), close=getfn("D3DKMTCloseAdapter");
    auto set=getfn("D3DKMTSetContextInProcessSchedulingPriority"), get=getfn("D3DKMTGetContextInProcessSchedulingPriority");
    if(!enumerate||!info||!create_device||!destroy_device||!create||!create_old||!destroy||!close||!set||!get) return 1;
    Adapter adapters[32]{}; Enum e{32,adapters};
    if(enumerate(&e)!=0||!e.count||e.count>32) return 2;
    U software=0;
    for(U i=0;i<e.count;++i) {
        U bits{};
        Info q{adapters[i].handle,15,&bits,4}; // KMTQAITYPE_ADAPTERTYPE
        if(!info(&q)&&(bits&5)==5) software=adapters[i].handle;
    }
    if(!software) return 3;
    alignas(8) U device[16]{}; device[0]=software;
    if(create_device(device)!=0||!device[3]) return 4;
    const U d=device[3];
    auto context = [&](Fn f) {
        // D3DKMT_CREATECONTEXT[ VIRTUAL ]: hDevice@0; EngineAffinity@8;
        // ClientHint@0x1c = D3DKMT_CLIENTHINT_DX11, hContext@0x20.
        alignas(8) U args[24]{};
        args[0]=d; args[2]=1; args[7]=11;
        return f(args)==0 ? args[8] : 0u;
    };
    const U a=context(create), b=context(create), old=context(create_old);
    bool all=true;
    auto report=[&](const char* label,bool ok){std::printf("%s: %d\n",label,ok);all &= ok;};
    auto is=[&](U h,I v){Priority p{h,123};return get(&p)==0&&p.value==v;};
    auto apply=[&](U h,I v){Priority p{h,v};return set(&p);};
    auto denied=[&](U h){Priority p{h,123};return get(&p)==invalid&&p.value==123&&apply(h,1)==invalid;};
    report("two virtual contexts default normal",a&&b&&a!=b&&is(a,0)&&is(b,0));
    report("relative priority and context isolation",apply(a,1)==0&&is(a,1)&&is(b,0)&&apply(b,1)==0&&is(b,1));
    report("reset priority",apply(a,0)==0&&is(a,0)&&is(b,1));
    bool range=true;
    for(I v:{-1,2,INT_MAX,INT_MIN}) range &= apply(a,v)==invalid&&is(a,0);
    report("invalid relative priority preserves state",range);
    report("invalid and wrong type preserve output",denied(0)&&denied(d));
    report("legacy context priority",old&&is(old,0)&&apply(old,1)==0&&is(old,1));
    bool buffer=set(nullptr)==invalid&&get(nullptr)==invalid;
    auto m=static_cast<unsigned char*>(VirtualAlloc(nullptr,8192,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    DWORD before{};
    if(!m) buffer=false;
    else {
        if(!VirtualProtect(m+4096,4096,PAGE_NOACCESS,&before)) buffer=false;
        else {
            auto partial=reinterpret_cast<Priority*>(m+4096-4);
            partial->context=a;
            buffer &= set(partial)==invalid&&get(partial)==invalid&&is(a,0);
        }
        VirtualFree(m,0,MEM_RELEASE);
    }
    report("null and partial buffers rejected",buffer);
    bool stale=true;
    for(U h:{a,b,old}) {U hcopy=h; stale &= h&&destroy(&hcopy)==0&&denied(h);}
    report("destroyed context rejected",stale);
    U dcopy=d;destroy_device(&dcopy);
    for(U i=0;i<e.count;++i) close(&adapters[i].handle);
    return all ? 0:5;
}
