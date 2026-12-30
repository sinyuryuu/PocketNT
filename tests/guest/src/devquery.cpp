// Lists of devices and classes by query (devquery.h), as pnputil and the Settings make them: all, by filter and by name, at once and by
// a callback.
#include <initguid.h>
#include <windows.h>
#include <cfgmgr32.h>
#include <devpropdef.h>

#include <cstdio>
#include <cstring>

DEFINE_DEVPROPKEY(kDesc, 0xa45c254e, 0xdf1c, 0x4efd, 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0, 2);
DEFINE_DEVPROPKEY(kHardware, 0xa45c254e, 0xdf1c, 0x4efd, 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0, 3);
DEFINE_DEVPROPKEY(kClass, 0xa45c254e, 0xdf1c, 0x4efd, 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0, 9);
DEFINE_DEVPROPKEY(kClassGuid, 0xa45c254e, 0xdf1c, 0x4efd, 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0, 10);
DEFINE_DEVPROPKEY(kFlags, 0xa45c254e, 0xdf1c, 0x4efd, 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0, 12);
DEFINE_DEVPROPKEY(kInstance, 0x78c34fc8, 0x104a, 0x4aca, 0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57, 256);
DEFINE_DEVPROPKEY(kStatus, 0x4340a6c5, 0x93fa, 0x4706, 0x97, 0x2c, 0x7b, 0x64, 0x80, 0x08, 0xa5, 0xa7, 2);
DEFINE_DEVPROPKEY(kOfClass, 0x259abffc, 0x50a7, 0x47ce, 0xaf, 0x08, 0x68, 0xc9, 0xa7, 0xd7, 0x33, 0x66, 2);

// What devquery.h, devquerydef.h and devfiltertypes.h have.
struct Key { DEVPROPKEY key; int store; PCWSTR locale; };
struct Property { Key key; ULONG type, size; const void* data; };
struct Object { int type; PCWSTR id; ULONG count; const Property* properties; };
struct Filter { ULONG how; Property with; };
struct Action { int action; union { int state; Object object; }; };
enum { kInterfaces = 1, kDevices = 3, kClasses = 7 };
enum { kLive = 1, kAll = 2, kLocalize = 4 };
enum : ULONG { kExists = 1, kEquals, kBitwiseAnd = 7, kBegins = 9, kListContains = 0x1000, kNot = 0x10000, kAnyCase = 0x20000, kOrOpen = 0x300000, kOrClose = 0x400000,
               kNotOpen = 0x500000, kNotClose = 0x600000 };
typedef void(WINAPI* Told)(void*, void*, const Action*);

static HMODULE cfgmgr;
template <class... A>
static HRESULT call(const char* name, A... a) {
    return reinterpret_cast<HRESULT(WINAPI*)(A...)>(GetProcAddress(cfgmgr, name))(a...);
}

struct Found {
    ULONG count = 0;
    const Object* all = nullptr;
    HRESULT result;  // after what the call fills in
    template <size_t K, size_t F>
    Found(int type, ULONG flags, const Key (&keys)[K], const Filter (&filters)[F], ULONG with = F)
        : result(call("DevGetObjects", type, flags, static_cast<ULONG>(flags & kAll ? 0 : K), flags & kAll ? nullptr : keys, with, with ? filters : nullptr, &count, &all)) {}
    ~Found() { if (all) call("DevFreeObjects", count, all); }
    bool every(bool (*right)(const Object&)) const {
        bool all_right = count > 0;
        for (ULONG i = 0; i < count; ++i) all_right &= right(all[i]);
        return all_right;
    }
};
static PCWSTR text(const Property& p) { return p.type == DEVPROP_TYPE_STRING ? static_cast<PCWSTR>(p.data) : L""; }
static bool is_disk(const Object& o) { return !wcsncmp(o.id, L"ROOT\\DISK\\", 10); }

static HANDLE listed;
static LONG added, states;
static void WINAPI told(void*, void*, const Action* a) {
    if (a->action == 1 && is_disk(a->object)) ++added;
    if (a->action == 0 && a->state == 1) ++states, SetEvent(listed);
}

int main() {
    cfgmgr = LoadLibraryW(L"cfgmgr32.dll");
    const Key keys[] = {{kInstance}, {kDesc}}, of_class[] = {{kOfClass}};
    const Filter none[1] = {};
    ULONG length = 0;
    CM_Get_Device_ID_List_SizeW(&length, nullptr, CM_GETIDLIST_FILTER_PRESENT);
    static WCHAR ids[1 << 15];
    CM_Get_Device_ID_ListW(nullptr, ids, 1 << 15, CM_GETIDLIST_FILTER_PRESENT);
    ULONG count = 0;
    for (PCWSTR p = ids; *p; p += wcslen(p) + 1) ++count;
    {
        Found all(kDevices, 0, keys, none, 0);
        printf("devices: %lx, as many as CM_Get_Device_ID_List %d, each by its name %d\n", all.result, all.count == count,
               all.every([](const Object& o) { return o.count == 2 && !wcscmp(text(o.properties[0]), o.id); }));
        Found more(kDevices, kAll, keys, none, 0);
        printf("all properties: %lx, some of each %d\n", more.result, more.every([](const Object& o) { return o.count > 5; }));
        Found classes(kClasses, kLocalize, of_class, none, 0);
        printf("classes: %lx, many %d, in words %d\n", classes.result, classes.count > 20,
               classes.every([](const Object& o) { return o.id[0] == '{' && *text(o.properties[0]) != '@'; }));
        Found interfaces(kInterfaces, 0, keys, none, 0);
        printf("interfaces: %lx\n", interfaces.result);
    }

    const GUID disk = {0x4d36e967, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};
    const WCHAR drive[] = L"diskdrive", hardware[] = L"root\\disk", root[] = L"HTREE\\";
    const ULONG started = 8;
    const Filter by_guid[] = {{kEquals, {{kClassGuid}, DEVPROP_TYPE_GUID, sizeof disk, &disk}}};
    const Filter by_text[] = {{kEquals | kAnyCase, {{kClass}, DEVPROP_TYPE_STRING, sizeof drive, drive}}};
    const Filter wrong_case[] = {{kEquals, {{kClass}, DEVPROP_TYPE_STRING, sizeof drive, drive}}};
    const Filter in_list[] = {{kListContains | kAnyCase, {{kHardware}, DEVPROP_TYPE_STRING, sizeof hardware, hardware}}};
    const Filter not_that[] = {{kEquals | kNot | kAnyCase, {{kClass}, DEVPROP_TYPE_STRING, sizeof drive, drive}}};
    const Filter either[] = {{kOrOpen}, {kBegins, {{kInstance}, DEVPROP_TYPE_STRING, sizeof root, root}}, {kEquals, {{kClassGuid}, DEVPROP_TYPE_GUID, sizeof disk, &disk}}, {kOrClose}};
    const Filter stopped[] = {{kNotOpen}, {kBitwiseAnd, {{kStatus}, DEVPROP_TYPE_UINT32, sizeof started, &started}}, {kNotClose}};
    const Filter nameless[] = {{kExists | kNot, {{kInstance}}}};
    {
        Found a(kDevices, 0, keys, by_guid), b(kDevices, 0, keys, by_text), c(kDevices, 0, keys, wrong_case), d(kDevices, 0, keys, in_list), e(kDevices, 0, keys, not_that);
        printf("the disk: by its class %lu %d, by name %lu %d, in the wrong case %lu, by hardware %lu %d; the others %d\n", a.count, a.every(is_disk), b.count, b.every(is_disk),
               c.count, d.count, d.every(is_disk), e.count == count - 1);
        Found f(kDevices, 0, keys, either), g(kDevices, 0, keys, stopped), h(kDevices, 0, keys, nameless);
        printf("the disk or the root: %lu; not started: %lx %lu; without a name: %lu\n", f.count, g.result, g.count, h.count);

        static Filter deep[4001];
        for (int i = 0; i < 2000; ++i) deep[i].how = kNotOpen, deep[4000 - i].how = kNotClose;
        deep[2000] = by_guid[0];
        const Filter flagged[] = {{kBitwiseAnd, {{kFlags}, DEVPROP_TYPE_UINT32, sizeof started, &started}}};
        WCHAR key[] = L"SYSTEM\\CurrentControlSet\\Enum\\ROOT\\DISK\\0000", name[] = L"ConfigFlags";
        const LSTATUS set = RegSetKeyValueW(HKEY_LOCAL_MACHINE, key, name, REG_DWORD, L"", 0);
        Found i(kDevices, 0, keys, deep), j(kDevices, 0, keys, flagged);
        RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, key, name);
        printf("the disk, 2000 times not: %lx %lu; a number of no bytes (%ld): %lx %lu\n", i.result, i.count, set, j.result, j.count);
    }

    for (PCWSTR id : (PCWSTR[]){L"root\\disk\\0000", L"ROOT\\NOTHERE\\0000"}) {
        ULONG n = 0;
        const Property* p = nullptr;
        const HRESULT r = call("DevGetObjectProperties", int{kDevices}, id, 0ul, 2ul, &keys[0], &n, &p);
        printf("one: %lx, %lu, %ls\n", r, n, n ? text(p[0]) : L"-");
        if (p) call("DevFreeObjectProperties", n, p);
    }

    listed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    void* q = nullptr;
    for (ULONG flags : (ULONG[]){0, kLive}) {
        added = states = 0;
        const HRESULT r = call("DevCreateObjectQuery", int{kDevices}, flags, 2ul, &keys[0], 1ul, &by_guid[0], Told{told}, static_cast<void*>(nullptr), &q);
        const DWORD w = WaitForSingleObject(listed, 5000);
        call("DevCloseObjectQuery", q);
        printf("%s: %lx, told %lu, of the disk %ld, of the end %ld, closed\n", flags ? "and what changes" : "by a callback", r, w, added, states);
    }
    added = states = 0;
    const HRESULT r = call("DevCreateObjectQueryFromIds", int{kDevices}, L"HTREE\\ROOT\\0\0ROOT\\DISK\\0000\0", 0ul, 2ul, &keys[0], 0ul, static_cast<const Filter*>(nullptr), Told{told},
                           static_cast<void*>(nullptr), &q);
    const DWORD w = WaitForSingleObject(listed, 5000);
    call("DevCloseObjectQuery", q);
    printf("those of a list: %lx, told %lu, of the disk %ld, of the end %ld\n", r, w, added, states);
}
